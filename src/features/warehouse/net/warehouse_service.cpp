#include "features/warehouse/net/warehouse_service.h"

#include "features/nodes/data/node_level_names.h"
#include "protocol/emit/storage_event_replies.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>
#include <string>

namespace aoc::net::world_state {

using aoc::protocol::emit::ItemInstanceCodec;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::ItemStorageEventWire;
using aoc::protocol::emit::OwnerInfoCodec;
using aoc::protocol::emit::PlainStorageWireState;
using aoc::protocol::emit::StorageEventReplies;
using aoc::protocol::emit::WarehouseComponentCodec;
using aoc::protocol::emit::WarehouseCostWire;
using aoc::protocol::emit::WarehouseId;
using aoc::protocol::emit::WarehouseRpcCodec;
using aoc::protocol::emit::WarehouseSummary;
using aoc::protocol::emit::WarehouseSummaryEntry;
using aoc::storage::pg::WarehouseStore;
using aoc::world::WarehouseCatalog;
using aoc::world::WarehouseNodeRecord;
using aoc::world::WarehouseViewer;

namespace {
std::vector<WarehouseCostWire> wire_costs(const std::vector<aoc::world::WarehouseCost>& costs) {
    std::vector<WarehouseCostWire> out;
    for (const auto& c : costs) out.push_back({static_cast<int64_t>(c.currency), static_cast<double>(c.value)});
    return out;
}

/// ENodeReputationRank's names (client type layout), for the log.
const char* rank_name(uint8_t rank) {
    static constexpr const char* kNames[] = {"Peasant", "Commoner", "Liege", "Noble", "Aristocrat"};
    return rank < 5 ? kNames[rank] : "?";
}

/// Why `gate` keeps an entry from `viewer`, the first term WarehouseCatalog::available refuses, in its order.
std::string why_shut(const aoc::world::WarehouseGate& gate, const WarehouseViewer& viewer) {
    using aoc::world::node_level_name;
    if (gate.never) return "is never open (its availability is false)";
    if (viewer.node_level < gate.min_level)
        return fmt::format("opens at {} ({}); the node is {} ({})", node_level_name(gate.min_level), int{gate.min_level},
                           node_level_name(viewer.node_level), int{viewer.node_level});
    if (gate.min_rank > viewer.effective_rank()) {
        if (!viewer.citizen)
            return fmt::format("needs a citizen of rank {} ({}); the character is not a citizen here", rank_name(gate.min_rank), int{gate.min_rank});
        // The rank held; under AOC_WAREHOUSE_CITIZEN_RANK=commoner a Peasant citizen is counted as a Commoner, and the log says both.
        const auto counted = viewer.effective_rank() != viewer.rank
                                 ? fmt::format(", counted as {} ({}) (AOC_WAREHOUSE_CITIZEN_RANK=commoner)", rank_name(viewer.effective_rank()),
                                               int{viewer.effective_rank()})
                                 : std::string{};
        return fmt::format("needs a citizen of rank {} ({}); the character is a citizen of rank {} ({}){}", rank_name(gate.min_rank),
                           int{gate.min_rank}, rank_name(viewer.rank), int{viewer.rank}, counted);
    }
    if (gate.citizen && !viewer.citizen) return "is for the node's citizens; the character is not one";
    return "is open";
}

}  // namespace

CargoLevel cargo_level_of(std::string_view setting) { return setting == "any" ? CargoLevel::Any : CargoLevel::Retail; }

CitizenRank citizen_rank_of(std::string_view setting) { return setting == "commoner" ? CitizenRank::Commoner : CitizenRank::Retail; }

bool WarehouseService::tab_open(const aoc::world::WarehouseTabRecord& tab, const WarehouseViewer& viewer) const {
    if (tab.crates && cargo_ == CargoLevel::Any && !tab.gate.never && tab.gate.min_rank == 0 && !tab.gate.citizen) return true;
    return WarehouseCatalog::available(tab.gate, viewer);
}

bool WarehouseService::free_tab_open(const aoc::world::WarehouseTabRecord* tab, bool crates, const WarehouseViewer& viewer) const {
    return tab && tab->crates == crates && tab->costs.empty() && tab_open(*tab, viewer);
}

bool WarehouseService::lists_free_tab(uint64_t def_id, bool crates, const WarehouseViewer& viewer) const {
    const auto* def = catalog_.storage_def(def_id);
    if (!def) return false;
    for (const auto tab_id : def->tabs)
        if (free_tab_open(catalog_.tab(tab_id), crates, viewer)) return true;
    return false;
}

WarehouseSummary WarehouseService::summary(const WarehouseNodeRecord& node, const WarehouseViewer& viewer) const {
    return summary_of({WarehouseComponentCodec::kAreaNode, static_cast<int64_t>(node.id)}, node, viewer);
}

WarehouseSummary WarehouseService::summary_of(const WarehouseId& id, const WarehouseNodeRecord& site, const WarehouseViewer& viewer,
                                              const std::vector<uint64_t>& unlocked) const {
    WarehouseSummary out;
    out.id = id;
    out.resource_def = static_cast<int64_t>(site.resource_def);
    out.crate_def = static_cast<int64_t>(site.crate_def);
    // A freehold's chest buys nothing, and the client's buttons follow this 239 alone (protocol-ref): its tabs are all unavailable and a chunk the character does not own has no row,
    // so no Buy button and no Upgrade appear. An owned chunk stays: a free one its gate lets through, or one bought at the node's clerk (`owned_components` lists the same).
    const bool chest = id.area == WarehouseComponentCodec::kAreaFreehold;
    for (const auto* chunk : catalog_.chunks_of(site.item_chunks_def)) {
        const bool is_unlocked = std::find(unlocked.begin(), unlocked.end(), chunk->id) != unlocked.end();
        const bool owned = (chunk->costs.empty() && WarehouseCatalog::available(chunk->gate, viewer)) || is_unlocked;
        if (chest && !owned) continue;
        // Already-purchased chunks stay available even if citizenship/rank/node-level gates later change (#1971).
        out.item_chunks.push_back({static_cast<int64_t>(chunk->id),
                                   is_unlocked || WarehouseCatalog::available(chunk->gate, viewer),
                                   wire_costs(chunk->costs)});
    }
    const auto tabs = [&](uint64_t def_id, std::vector<WarehouseSummaryEntry>& into) {
        if (const auto* def = catalog_.storage_def(def_id))
            for (const auto tab_id : def->tabs)
                if (const auto* tab = catalog_.tab(tab_id)) {
                    const bool is_unlocked = std::find(unlocked.begin(), unlocked.end(), tab->id) != unlocked.end();
                    into.push_back({static_cast<int64_t>(tab->id), !chest && (is_unlocked || tab_open(*tab, viewer)),
                                    wire_costs(tab->costs)});
                }
    };
    tabs(site.resource_def, out.material_tabs);
    tabs(site.crate_def, out.crate_tabs);
    return out;
}

std::optional<WarehouseNodeRecord> WarehouseService::site_of(const WarehouseId& id, int64_t gate_node) const {
    if (id.area == WarehouseComponentCodec::kAreaNode)
        if (const auto* node = catalog_.node(static_cast<uint64_t>(id.record))) return *node;
    // INFERRED (no capture has a freehold window; docs/freeholds.md:753-787 is the probe that reached the 206): a freehold chest shows the character's shared personal items plus a materials store of the
    // estate's own (#216, "Retail split"). The materials are the estate's record over the Freehold area's one-tab definition, no crate tabs (WarehouseCatalog::kFreeholdStorageDef), kept under the estate;
    // the item chunks are the character's one item storage (WarehouseStore::kGlobalItems, #1638), the free ones by the chunk definition of the node under the estate, so a deposit at the chest is in every clerk's window and the other way round. A node that is not in
    // the catalog or names no chunk definition (15 of the catalog's 78: 14 test nodes and Verra_Lawless_Desert, whose clerk shows no item chunks; none of them is the node under any estate: test_freehold_wiring_data) has
    // no chunks for a clerk to show, so the chest shows none either: nothing here, rather than the Default chunks under a node key where no clerk would show them. That the estate exists and is the caller's is the caller's to have checked (the freehold service).
    if (id.area == WarehouseComponentCodec::kAreaFreehold && id.record != 0) {
        const auto* gate = catalog_.node(static_cast<uint64_t>(gate_node));
        if (!gate || !gate->item_chunks_def) return std::nullopt;
        return WarehouseNodeRecord{static_cast<uint64_t>(id.record), "Freehold", WarehouseCatalog::kFreeholdStorageDef, 0, gate->item_chunks_def};
    }
    return std::nullopt;
}

std::optional<aoc::storage::pg::WarehouseHolding> WarehouseService::read_holding(const std::string& client_key, const WarehouseNodeRecord& site) {
    auto own = sink_.holding(client_key, site.id);
    if (!own) return std::nullopt;
    auto items = sink_.holding(client_key, WarehouseStore::kGlobalItems);
    if (!items) return std::nullopt;
    return split_holding(*own, *items);
}

aoc::storage::pg::WarehouseHolding WarehouseService::split_holding(const aoc::storage::pg::WarehouseHolding& own, const aoc::storage::pg::WarehouseHolding& items) const {
    aoc::storage::pg::WarehouseHolding out;
    const auto is_chunk = [&](uint64_t record) { return catalog_.chunk(record) != nullptr; };
    for (const auto& [record, slots] : own.containers)
        if (!is_chunk(record)) out.containers.emplace(record, slots);
    for (const auto& [record, slots] : items.containers)
        if (is_chunk(record)) out.containers.emplace(record, slots);
    for (const auto record : own.unlocked)
        if (!is_chunk(record)) out.unlocked.push_back(record);
    for (const auto record : items.unlocked)
        if (is_chunk(record)) out.unlocked.push_back(record);
    out.specialized = own.specialized;
    return out;
}

bool WarehouseService::offer(const std::string& client_key, int64_t node, uint64_t clerk) {
    if (!offer_window(client_key, {WarehouseComponentCodec::kAreaNode, node}, kAccessConfig, clerk, node)) return false;
    sessions_[client_key].offered->caravan = true;  // the Caravan Master's Storage button: no crate is deleted while its window is open (delete_stored)
    return true;
}

bool WarehouseService::offer_window(const std::string& client_key, const WarehouseId& id, uint8_t access_config, uint64_t anchor,
                                    int64_t gate_node) {
    const auto site = site_of(id, gate_node);
    if (!site || (!site->resource_def && !site->crate_def && !site->item_chunks_def)) return false;
    auto& session = sessions_[client_key];
    session.offered = Offer{id, gate_node, access_config};
    session.clerk = anchor;
    return true;
}

std::optional<uint64_t> WarehouseService::clerk_of(const std::string& client_key) const {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.offered) return std::nullopt;
    return it->second.clerk;
}

void WarehouseService::withdraw(const std::string& client_key) {
    on_close(client_key);
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return;
    it->second.offered.reset();
    it->second.clerk = 0;
}

bool WarehouseService::open_window(const std::string& client_key, int64_t node, uint64_t clerk) {
    return open_window(client_key, WarehouseId{WarehouseComponentCodec::kAreaNode, node}, kAccessConfig, clerk, node);
}

bool WarehouseService::open_window(const std::string& client_key, const WarehouseId& id, uint8_t access_config, uint64_t anchor,
                                   int64_t gate_node) {
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        spdlog::info("[Warehouse] {} refused warehouse open: Corrupted", client_key);
        return false;
    }
    if (!offer_window(client_key, id, access_config, anchor, gate_node)) return false;
    sessions_[client_key].offered->needs_visit = true;
    aoc::protocol::emit::WarehouseVisit window;
    window.id = id;
    window.access_config = access_config;
    return sink_.send_controller_rpc(client_key, WarehouseRpcCodec::kOpenWindow, WarehouseRpcCodec::open_window(window));
}

WarehouseService::Component* WarehouseService::find(Session& session, uint64_t guid) {
    for (auto& [key, component] : session.components)
        if (component.guid == guid && in_window(session, key)) return &component;
    return nullptr;
}
const WarehouseService::Component* WarehouseService::find(const Session& session, uint64_t guid) const {
    for (const auto& [key, component] : session.components)
        if (component.guid == guid && in_window(session, key)) return &component;
    return nullptr;
}

std::vector<uint64_t> WarehouseService::stored_catalog_nodes(const std::string& client_key) {
    auto nodes = sink_.stored_nodes(client_key);
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](uint64_t node) { return catalog_.node(node) == nullptr; }), nodes.end());
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return nodes;
}

bool WarehouseService::owned_components(const std::string& client_key, Session& session, Owned& out) {
    const auto& site = session.site;
    const auto& unlocked = session.holding.unlocked;
    const auto make = [&](uint64_t record, Component::Kind kind, uint32_t capacity, uint32_t columns, uint32_t rows,
                          int32_t index) -> Component* {
        const ComponentKey key{session.window.area, session.window.record, record};
        auto it = session.components.find(key);
        if (it == session.components.end()) {
            const auto guid = sink_.mint_component(client_key);
            if (!guid) {
                spdlog::warn("[Warehouse] No component GUID left for {}", client_key);
                return nullptr;
            }
            Component component;
            component.guid = guid;
            component.record = record;
            component.kind = kind;
            component.capacity = capacity;
            component.columns = columns;
            component.rows = rows;
            component.index = index;
            if (kind == Component::Kind::MaterialTab) {
                // A tab specialized in an earlier session comes back in its kind's shape (docs/warehouse.md "Specialization").
                const auto stored = session.holding.specialized.find(record);
                if (const auto* special = stored == session.holding.specialized.end() ? nullptr : catalog_.specialized_tab(stored->second)) {
                    component.specialized = special->id;
                    component.columns = special->columns;
                    component.rows = special->rows;
                    component.capacity = special->columns * special->rows;
                    component.modifiers = special->modifiers;
                }
            }
            it = session.components.emplace(key, component).first;
        }
        // The key the component is stored under: an item chunk is the character's at every window (WarehouseStore::kGlobalItems), a tab is the window's record's.
        it->second.store = kind == Component::Kind::Chunk ? WarehouseStore::kGlobalItems : static_cast<uint64_t>(session.window.record);
        return &it->second;
    };
    const auto& viewer = session.viewer;
    // Material tabs: the free ones (no cost) the gates allow, in the definition's order, then the bought in purchase
    // order. The base tab is index 0, the n-th bought tab n (expand_storage_material f133: index 1).
    if (const auto* def = catalog_.storage_def(site.resource_def)) {
        int32_t bought = 0;
        std::vector<uint64_t> bought_order;
        for (const auto record : unlocked)
            if (std::find(def->tabs.begin(), def->tabs.end(), record) != def->tabs.end()) bought_order.push_back(record);
        for (const auto tab_id : def->tabs) {
            const auto* tab = catalog_.tab(tab_id);
            if (!free_tab_open(tab, false, viewer)) continue;
            auto* component = make(tab->id, Component::Kind::MaterialTab, def->slots_per_tab(), def->columns, def->rows, 0);
            if (!component) return false;
            out.tabs.push_back(component);
        }
        for (const auto record : bought_order) {
            auto* component = make(record, Component::Kind::MaterialTab, def->slots_per_tab(), def->columns, def->rows, ++bought);
            if (!component) return false;
            out.tabs.push_back(component);
        }
    }
    if (const auto* def = catalog_.storage_def(site.crate_def)) {
        for (const auto tab_id : def->tabs) {
            const auto* tab = catalog_.tab(tab_id);
            if (!tab || !tab->crates || !tab->costs.empty()) continue;
            if (!tab_open(*tab, viewer)) {
                out.withheld_crates.push_back(tab);
                continue;
            }
            auto* component = make(tab->id, Component::Kind::CrateTab, def->slots_per_tab(), def->columns, def->rows, 0);
            if (!component) return false;
            out.crates.push_back(component);
        }
    }
    // Item chunks: the free ones of the site's definition its gates allow, then every chunk bought, at any clerk (the one item storage, #1638), in purchase
    // order. A site that names no chunk definition (Verra_Lawless_Desert, the test nodes) shows none, as before. INFERRED: no capture shows a window whose 239 does
    // not list a bought chunk it delivers (a starting area's definition lists _Default alone); the client draws the item grid from the container list (section 8).
    if (!site.item_chunks_def) return true;
    for (const auto* chunk : catalog_.chunks_of(site.item_chunks_def)) {
        if (!chunk->costs.empty() || !WarehouseCatalog::available(chunk->gate, viewer)) continue;
        auto* component = make(chunk->id, Component::Kind::Chunk, chunk->slots, 0, 0, 0);
        if (!component) return false;
        out.chunks.push_back(component);
    }
    for (const auto record : unlocked)
        if (const auto* chunk = catalog_.chunk(record)) {
            auto* component = make(record, Component::Kind::Chunk, chunk->slots, 0, 0, 0);
            if (!component) return false;
            out.chunks.push_back(component);
        }
    return true;
}

aoc::protocol::emit::WarehouseTabComponent WarehouseService::tab_wire(const Session& session, const Component& component,
                                                                      const std::array<uint32_t, 4>& player) const {
    const auto* tab = catalog_.tab(component.record);
    aoc::protocol::emit::WarehouseTabComponent wire;
    wire.area = session.window.area;
    wire.node = session.window.record;
    wire.player = player;
    wire.index = component.index;
    wire.tab_record = static_cast<int64_t>(component.record);
    wire.crates = component.kind == Component::Kind::CrateTab;
    wire.member = tab && tab->member;
    wire.specialized = static_cast<int64_t>(component.specialized);
    for (const auto& modifier : component.modifiers) wire.modifiers.push_back({modifier.tag, modifier.multiply, modifier.value});
    return wire;
}

uint32_t WarehouseService::shown_capacity(const Session& session, const Component& component) {
    if (component.kind != Component::Kind::Chunk) return component.capacity;
    const auto held = session.holding.containers.find(component.record);
    if (held == session.holding.containers.end() || held->second.empty()) return component.capacity;
    return std::max(component.capacity, held->second.rbegin()->first + 1);
}

PlainStorageWireState WarehouseService::payload_of(const Session& session, const Component& component) const {
    const auto capacity = shown_capacity(session, component);
    PlainStorageWireState state{static_cast<uint16_t>(capacity), {}, "",
                                {static_cast<double>(component.columns), static_cast<double>(component.rows)}};
    state.empty_slot_index_zero = true;  // retail's warehouse payloads (docs/warehouse.md section 3)
    const auto held = session.holding.containers.find(component.record);
    if (held != session.holding.containers.end())
        for (const auto& [slot, item] : held->second) {
            // The wire codec rejects cells outside MaximumItems. Keep them in the full holding (whole-container writes replace the rows), but leave them out of this display snapshot.
            if (slot >= capacity) {
                spdlog::warn("[Warehouse] Slot {} of container {:#x} is past capacity {}; not shown to the client, kept in the container and in the database", slot, component.record, capacity);
                continue;
            }
            if (!item.creation) {
                spdlog::warn("[Warehouse] Slot {} of container {:#x} has no creation state; not shown to the client, kept in the container and in the database", slot, component.record);
                continue;
            }
            state.occupied_slots.emplace(slot, ItemInstanceCodec::from_owned(item));
        }
    return state;
}

WarehouseComponentDelivery WarehouseService::listing(const Session& session, const Owned& owned, const std::array<uint32_t, 4>& player,
                                                     bool material_ids) const {
    WarehouseComponentDelivery delivery;
    const auto list_of = [&](const std::vector<Component*>& components) {
        OwnerInfoCodec::ContainerList list;
        list.size = static_cast<uint16_t>(components.size());
        for (size_t i = 0; i < components.size(); ++i)
            list.changed.push_back({static_cast<uint32_t>(i + 1), guid_of(components[i]->guid)});
        return list;
    };
    const auto tabs = [&](const std::vector<Component*>& components) {
        for (auto* component : components) {
            // A tab's bReadOnly (handle 16) follows the window: set for a remote view, cleared when it is local again.
            if (component->created) {
                if (component->read_only != session.remote) delivery.read_only.push_back({component->guid, session.remote});
                continue;
            }
            delivery.tabs.push_back({component->guid, tab_wire(session, *component, player)});
            if (session.remote) delivery.read_only.push_back({component->guid, true});
        }
    };
    tabs(owned.tabs);
    tabs(owned.crates);
    for (auto* component : owned.chunks)
        if (!component->created) delivery.chunks.push_back({component->guid, {player, static_cast<int64_t>(component->record)}});
    const auto& site = session.site;
    const auto lists = WarehouseComponentCodec::lists_for(session.window.area);  // which OwnerInfo lists this area's window fills
    if (site.resource_def && lists.resource) delivery.lists.*lists.resource = list_of(owned.tabs);
    if (site.resource_def && lists.resource_also) delivery.lists.*lists.resource_also = list_of(owned.tabs);  // a freehold's tab is in h67 AND h69: see WarehouseComponentCodec::lists_for
    if (site.crate_def && lists.crates) delivery.lists.*lists.crates = list_of(owned.crates);
    if (site.item_chunks_def && lists.items) delivery.lists.*lists.items = list_of(owned.chunks);
    // The windows the Materials and Cargo accordions list (OwnerInfo 73 / 74): 74 SEEN at a processing station's F (ranger pkt110, no 73 there),
    // 73 inferred for a visit.
    const OwnerInfoCodec::WarehouseIdList window_ids{{{session.window.area, session.window.record}}};
    if (material_ids && !owned.tabs.empty() && lists.material_ids) delivery.lists.*lists.material_ids = window_ids;
    if (!owned.crates.empty() && lists.crate_ids) delivery.lists.*lists.crate_ids = window_ids;
    return delivery;
}

void WarehouseService::mark_listed(Session& session, const Owned& owned) {
    const auto key_of = [&](const Component* component) { return ComponentKey{session.window.area, session.window.record, component->record}; };
    session.listed = true;
    session.listed_tabs.clear();
    session.listed_chunks.clear();
    for (const auto* component : owned.tabs) session.listed_tabs.push_back(key_of(component));
    for (const auto* component : owned.chunks) session.listed_chunks.push_back(key_of(component));
}

bool WarehouseService::send_payload(const std::string& client_key, const Session& session, const Component& component) {
    return sink_.send_payload(client_key, component.guid, payload_of(session, component));
}

bool WarehouseService::send_summary(const std::string& client_key, Session& session) {
    session.viewer = viewer_of(client_key, static_cast<uint64_t>(session.gate_node));
    return sink_.send_controller_rpc(client_key, WarehouseRpcCodec::kReceiveSummary,
                                     WarehouseRpcCodec::summary(summary_of(session.window, session.site, session.viewer, session.holding.unlocked)));
}

void WarehouseService::report(const std::string& client_key, uint8_t error) {
    sink_.send_pawn_rpc(client_key, WarehouseRpcCodec::kReportError, WarehouseRpcCodec::report_error(error));
}

bool WarehouseService::on_visit(const std::string& client_key, const aoc::protocol::emit::WarehouseVisit& visit) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.offered) {
        spdlog::info("[Warehouse] {} visits {:#x} (area {}) with no clerk's window open for it; ignored", client_key,
                     static_cast<uint64_t>(visit.id.record), visit.id.area);
        return false;
    }
    auto& session = it->second;
    // The offered window is the local one. Another node's window is viewed from it, read-only
    // (docs/retail-remote-warehouse-view.md): only a node window, only while a clerk's window is offered, and nothing
    // in it can be moved, bought or specialized (on_storage_event, on_purchase, on_specialize refuse it).
    const bool remote = !(session.offered->id == visit.id);
    if (remote && visit.id.area != WarehouseComponentCodec::kAreaNode) {
        spdlog::info("[Warehouse] {} visits {:#x} (area {}) away from the offered window; only another node's storage is viewed remotely",
                     client_key, static_cast<uint64_t>(visit.id.record), visit.id.area);
        return false;
    }
    const int64_t gate = remote ? visit.id.record : session.offered->gate_node;
    const auto site = site_of(visit.id, gate);
    if (!site) return false;
    // A remote view is only for a node where the character keeps something: every window mints component GUIDs from the connection's budget
    // (kWarehouseComponentSlots), so browsing is bounded by the nodes the player really uses. Any other node is refused like an unknown window.
    const auto stored = stored_catalog_nodes(client_key);
    if (remote && std::find(stored.begin(), stored.end(), static_cast<uint64_t>(visit.id.record)) == stored.end()) {
        spdlog::info("[Warehouse] {} visits {} ({:#x}) remotely, but keeps nothing there; refused", client_key, site->name, site->id);
        return false;
    }
    // What the database holds is read BEFORE anything of the session changes, and a read that failed is no empty warehouse: the moves that follow write whole containers from this holding, so a
    // window opened over "nothing" would let the first deposit erase what the character keeps here. The window does not open, the client is told the database failed, and a later visit reads again.
    // Two keys are read, the window's own (its tabs) and the item storage's (WarehouseStore::kGlobalItems); either failing opens nothing.
    auto held = read_holding(client_key, *site);
    if (!held) {
        spdlog::warn("[Warehouse] What {} keeps at {} ({:#x}) or in its item storage could not be read: the window does not open, and nothing is written over it", client_key,
                     site->name, site->id);
        report(client_key, kErrorDatabase);
        return false;
    }
    // The window changes while one is open (local A -> remote B, or back): A's tabs go read-only the way a close does, before B's are delivered. The sidebar
    // lists (73 / 74) are not emptied in between: B's visit sends its own, in the same order. The client re-selects the sidebar row by its index after every
    // redraw, and a redraw over an empty list forgets the pick, so the next one selected row 0, the clerk's town (docs/retail-remote-warehouse-view.md).
    const bool was_open_here = session.open && session.window == visit.id;
    const bool switching = session.open && !was_open_here;
    if (switching) {
        session.open = false;
        end_listing(client_key, session, visit.id.area);
    }
    // The visit replaces whatever was listed, and until its own lists are on the client nothing is: a visit that fails below (no component GUID
    // left, a send that failed) must not leave an earlier node's tabs listed under this node's window and holding, where a station's F here would
    // find them "listed already" and a Claim to Warehouse would be planned into the other node's tabs from this node's rows.
    session.listed = false;
    session.listed_tabs.clear();
    session.listed_chunks.clear();
    session.station_at.reset();
    // A window of another record than the last one this connection had (open or not): the components the client already holds of it carry the contents of its earlier visit,
    // so their payloads are sent again from what the database holds now (a component not created yet is delivered whole with its first payload). That covers the item chunks too:
    // they are one store under every window (WarehouseStore::kGlobalItems), each window's chunk a component of its own, so what another window put in is not in this one's copy.
    const bool rebind = session.window.area != 0 && !(session.window == visit.id);
    session.window = visit.id;
    session.site = *site;
    session.gate_node = gate;
    session.remote = remote;
    session.viewer = viewer_of(client_key, static_cast<uint64_t>(session.gate_node));
    session.holding = std::move(*held);
    std::set<const Component*> shown_before;  // created on the client before this visit
    for (const auto& [key, component] : session.components)
        if (in_window(session, key) && component.created) shown_before.insert(&component);
    Owned owned;
    if (!owned_components(client_key, session, owned)) {
        // The switch left the sidebar lists to this visit, which failed: they end the way a close ends them, or the client would show the rows of a window that is not open.
        if (switching) end_listing(client_key, session);
        report(client_key, kErrorGeneral);
        return false;
    }
    const auto player = sink_.player_guid(client_key);
    auto delivery = listing(session, owned, player, true);
    const auto lists = WarehouseComponentCodec::lists_for(visit.id.area);
    // The windows the Materials and Cargo accordions list (OwnerInfo 73 / 74). INFERRED: no capture carries either list (docs/warehouse.md section 3), so
    // neither its content nor its order is captured. The OFFERED window first (the clerk's own: on a local visit it is the visited one, the shape the 2026-10-02 round
    // showed working), then every other node where this character keeps something that has material tabs (73) or a crate tab (74), ascending;
    // docs/retail-remote-warehouse-view.md, "The sidebar lists". The sidebar must always offer the way back: after a remote visit to a node where the character keeps
    // something, with nothing kept at the clerk's own town, the visited window first would drop the clerk's town and the player could not return (live round 2026-10-29).
    OwnerInfoCodec::WarehouseIdList material_ids, crate_ids;
    const auto& offered_id = session.offered->id;
    const std::pair<uint8_t, int64_t> offered_entry{offered_id.area, offered_id.record};
    // The offered window enters a list when the viewer's gates let a tab of that kind through: on a local visit that is what the visit delivers (owned.tabs / owned.crates);
    // on a remote one it is judged like another node, by the offered window's own site and gate node (cached state: no database read, no mint).
    bool offered_materials = !owned.tabs.empty(), offered_crates = !owned.crates.empty();
    if (remote) {
        const auto offered_site = site_of(offered_id, session.offered->gate_node);
        const auto offered_viewer = viewer_of(client_key, static_cast<uint64_t>(session.offered->gate_node));
        offered_materials = offered_site && lists_free_tab(offered_site->resource_def, false, offered_viewer);
        offered_crates = offered_site && lists_free_tab(offered_site->crate_def, true, offered_viewer);
    }
    if (offered_materials) material_ids.ids.push_back(offered_entry);
    if (offered_crates) crate_ids.ids.push_back(offered_entry);
    for (const auto node : stored) {
        if (offered_id.area == WarehouseComponentCodec::kAreaNode && static_cast<int64_t>(node) == offered_id.record) continue;
        const auto* other = catalog_.node(node);
        if (!other) continue;
        const std::pair<uint8_t, int64_t> entry{WarehouseComponentCodec::kAreaNode, static_cast<int64_t>(node)};
        // Another node enters by the same test as the offered window on a remote visit, judged by that node's own level, citizenship and rank (viewer_of reads the
        // connection's cached state: no database read, no mint). So a node whose Cargo tab is shut to the character is in 74 neither before nor after it is visited.
        // Bought tabs are not counted for another node: they need the holding read, which only a visit does.
        const auto viewer = viewer_of(client_key, node);
        if (lists_free_tab(other->resource_def, false, viewer)) material_ids.ids.push_back(entry);
        if (lists_free_tab(other->crate_def, true, viewer)) crate_ids.ids.push_back(entry);
    }
    // A visit to the window that is already open (no close ran), or after a switch (which left the lists to it), that has nothing for a list the client still holds
    // must send it empty, or the client keeps the stale entries (a Cargo gate shut since): the flag stays set until the empty list went out.
    const bool shown = was_open_here || switching;
    const bool send_material = !material_ids.ids.empty() && lists.material_ids;
    const bool send_crates = !crate_ids.ids.empty() && lists.crate_ids;
    const bool empty_material = shown && session.sent_material_ids && !send_material && lists.material_ids;
    const bool empty_crates = shown && session.sent_crate_ids && !send_crates && lists.crate_ids;
    session.sent_material_ids = send_material || (shown && session.sent_material_ids);
    session.sent_crate_ids = send_crates || (shown && session.sent_crate_ids);
    // These replace the visited window alone that `listing` put in 73 / 74 (a processing station's F sends that shape, ranger pkt110).
    if (lists.material_ids) {
        auto& sent = delivery.lists.*lists.material_ids;
        if (send_material || empty_material) sent = material_ids; else sent.reset();
    }
    if (lists.crate_ids) {
        auto& sent = delivery.lists.*lists.crate_ids;
        if (send_crates || empty_crates) sent = crate_ids; else sent.reset();
    }
    if (!sink_.send_components(client_key, delivery)) return false;
    if (empty_material) session.sent_material_ids = false;
    if (empty_crates) session.sent_crate_ids = false;
    for (auto* group : {&owned.tabs, &owned.crates, &owned.chunks})
        for (auto* component : *group) {
            component->created = true;
            component->read_only = remote && component->kind != Component::Kind::Chunk;
        }
    session.open = true;
    if (session.offered) session.offered->needs_visit = false;
    if (rebind)
        for (auto* group : {&owned.tabs, &owned.crates, &owned.chunks})
            for (auto* component : *group)
                if (shown_before.count(component)) send_payload(client_key, session, *component);
    mark_listed(session, owned);  // station_at stays reset: the clerk's window, which settle_warehouse holds to the clerk, not to a station
    spdlog::info("[Warehouse] {} visits {} ({:#x}){}: {} tab(s), {} crate tab(s), {} chunk(s)", client_key, site->name,
                 site->id, remote ? " remotely, read-only" : "", owned.tabs.size(), owned.crates.size(), owned.chunks.size());
    // A Cargo tab its gate keeps shut is named with the reason (round 7, C1): the window then shows no Cargo and says nothing of why -- what the retail
    // client draws for a crate tab that is not available is not captured, so the player is told nothing here either.
    // The gates are the gate node's: a window over another record (a freehold chest's) says which node that is.
    const auto judged_by = static_cast<uint64_t>(session.gate_node) == site->id
                               ? std::string{} : fmt::format(" (its gates are judged by node {:#x})", static_cast<uint64_t>(session.gate_node));
    for (const auto* tab : owned.withheld_crates)
        spdlog::info("[Warehouse] {} visits {}: the Cargo tab {} {}{}", client_key, site->name, tab->name, why_shut(tab->gate, session.viewer), judged_by);
    return send_summary(client_key, session);
}

bool WarehouseService::on_summary_request(const std::string& client_key, const WarehouseId& id) {
    const auto it = sessions_.find(client_key);
    // The clerk's window (206) is followed by an 814 alone, no 1012 (live, 2026-10-02): the visit the caravan
    // master's 283 path makes first is made here, for the window the clerk offered (open_window sets needs_visit;
    // a window still open for another settlement needs the same visit, which on_visit switches cleanly).
    if (it != sessions_.end() && it->second.offered && it->second.offered->id == id && (!it->second.open || it->second.offered->needs_visit)) {
        it->second.offered->needs_visit = false;
        return on_visit(client_key, aoc::protocol::emit::WarehouseVisit{id, it->second.offered->access_config});
    }
    // An 814 for another id than the open window is NOT the sidebar pick: the client sends it at the end of a redraw (HandleResourceContainersChanged
    // protocol-ref, HandleItemContainersChanged protocol-ref, the specialization protocol-ref) and RequestWarehouseSummary protocol-ref names the town the pick
    // chose. The pick is the 158 (on_fetch). The 21ea1b412 reading of it as the visit rested on timing alone.
    if (it == sessions_.end() || !it->second.open || !(it->second.window == id)) {
        spdlog::info("[Warehouse] {} asks the summary of {:#x} (area {}) with no window it belongs to; ignored",
                     client_key, static_cast<uint64_t>(id.record), id.area);
        return false;
    }
    return send_summary(client_key, it->second);
}

bool WarehouseService::on_fetch(const std::string& client_key, const aoc::protocol::emit::WarehouseFetch& fetch) {
    const auto it = sessions_.find(client_key);
    if (it != sessions_.end() && it->second.open && it->second.offered && !(it->second.window == fetch.id)) {
        // The Cargo picker's refresh is no pick (live log 2026-10-29 12:37:53, rogue at the Briarmoor clerk). The sidebar visit to Bonfire was a 158 at 53.359; 82 ms later a 158 for Briarmoor,
        // the window's own town, came in the same packet as an 814 and took the grid back to the local window, while every 814 after it still named Bonfire (menu+0x570, written by
        // HandleMaterialNodeSelected protocol-ref before its send at protocol-ref, so that 158 did not come from the material picker). The only other 158 sender found in the client is the Cargo
        // picker, HandleCargoNodeSelected protocol-ref -> protocol-ref, which sends StorageType 1 on every call with no check (protocol-ref-protocol-ref); its selection is the window's own town (first
        // in OwnerInfo 74). The Cargo redraw calls it for its selected row at the end of every rebuild (HandleCargoContainersChanged protocol-ref, the call at protocol-ref). So a 158 with StorageType 1 for another id never moves the window; a remote
        // Cargo view through the Cargo picker is not supported yet (docs/retail-remote-warehouse-view.md).
        if (fetch.storage_type == 1) {
            spdlog::info("[Warehouse] {} fetches the Cargo of {:#x} (area {}, storage type {}) while {:#x} is open: the Cargo picker's refresh, not a pick of the window; ignored", client_key,
                         static_cast<uint64_t>(fetch.id.record), fetch.id.area, fetch.storage_type, static_cast<uint64_t>(it->second.window.record));
            return false;
        }
        // The sidebar pick of a town the window does not show: HandleMaterialNodeSelected protocol-ref scans OwnerInfo 69 for a component of that town and,
        // finding none, sends ServerFetchWarehouse (158) at protocol-ref with StorageType 0 (General, the material tabs).
        // The grid shows every live component of OwnerInfo 69 / 70 (collector protocol-ref -> protocol-ref), so the pick is the visit: on_visit replaces both
        // lists with the picked town's (the offered id is back to local, writable). The fetch is then answered for the window now open.
        spdlog::info("[Warehouse] {} fetches {:#x} (area {}, storage type {}) while {:#x} is open: the sidebar pick, taken as the visit", client_key,
                     static_cast<uint64_t>(fetch.id.record), fetch.id.area, fetch.storage_type, static_cast<uint64_t>(it->second.window.record));
        if (!on_visit(client_key, aoc::protocol::emit::WarehouseVisit{fetch.id, it->second.offered->access_config})) return false;
    } else if (it == sessions_.end() || !it->second.open || !(it->second.window == fetch.id)) {
        spdlog::info("[Warehouse] {} fetches {:#x} (area {}, storage type {}) with no window it belongs to; ignored", client_key,
                     static_cast<uint64_t>(fetch.id.record), fetch.id.area, fetch.storage_type);
        return false;
    }
    // EResourceStorageType: General 0 is the material tabs, Crates 1 the crate tab (put_crate f121 / f130).
    const auto wanted = fetch.storage_type == 1 ? Component::Kind::CrateTab : Component::Kind::MaterialTab;
    bool any = false;
    for (const auto& [key, component] : it->second.components)
        if (in_window(it->second, key) && component.created && component.kind == wanted)
            any = send_payload(client_key, it->second, component) || any;
    return any;
}

bool WarehouseService::on_request_data(const std::string& client_key, uint64_t component) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return false;
    const auto* found = find(it->second, component);
    return found && found->created && send_payload(client_key, it->second, *found);
}

bool WarehouseService::names_component(const std::string& client_key, const ItemStorageEventWire& event) const {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return false;
    if (find(it->second, event.source.storage.ObjectId)) return true;
    return std::any_of(event.targets.begin(), event.targets.end(), [&](const auto& target) {
        return find(it->second, target.storage.ObjectId) != nullptr;
    });
}

void WarehouseService::on_storage_event(const std::string& client_key, const ItemStorageEventWire& event) {
    using Type = ItemStorageEventCodec::EventType;
    // A delete is a Remove (delete_stored), and its refusal is NOT echoed: the client's 236 apply (protocol-ref -> protocol-ref -> protocol-ref) reads no status, so an echoed Remove takes the
    // stack out of the client's grid while the store keeps it -- the round-10 report "the item vanishes from the UI but remains in the slot". The client takes nothing out when it asks
    // (UTetrisResourceContainer::HandleDeleteItem protocol-ref only sends), so its view is already the store's; the named component's payload goes again for a stale one. The same rule
    // (ItemStorageEventCodec::echo_would_remove) holds for Pack Crates, the wagon's store and the carried containers.
    const bool removal = deletes_ && ItemStorageEventCodec::echo_would_remove(event);
    const auto refuse = [&](uint8_t status, const char* why) {
        // A refused request is logged as what the client really named (the live round of 2026-10-04 had a drag of a crate refused with no word on what had been asked) and answered with the request echoed under the status.
        spdlog::info("[Warehouse] {}'s storage event is refused: {}; the request: {}", client_key, why, ItemStorageEventCodec::describe(event));
        if (removal) {
            resend_named(client_key, event);
            return;
        }
        if (const auto encoded = ItemStorageEventCodec::refusal(event, static_cast<ItemStorageEventCodec::Status>(status)))
            sink_.send_controller_rpc(client_key, kClientReceiveStorageEvent, *encoded);  // the request echoed with its status
    };
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.open) return refuse(kInvalidContainer, "the window is not open");
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        return refuse(static_cast<uint8_t>(ItemStorageEventCodec::Status::AccessDenied), "the character is Corrupted");
    }
    auto& session = it->second;
    // Deposits and withdrawals only at the local settlement: a remote window is read-only whatever the client's
    // bReadOnly says (its drop and right-click never read it, protocol notes).
    if (session.remote && names_component(client_key, event))
        return refuse(static_cast<uint8_t>(ItemStorageEventCodec::Status::AccessDenied), "storage at another settlement is read-only");
    if (removal) return delete_stored(client_key, session, event, refuse);
    // A drag is a Move on every container, a drop on an item that cannot merge a Swap, and a right-click transfer is a Fill: the client's drop builds only Move and Swap (UTetrisInventorySlot::FinalizeDrop protocol-ref,
    // UInventorySlotBase::FinalizeDrop protocol-ref), its right-click only Fill (RMBTransferItem protocol-ref), protocol notes. A Move onto an empty slot or an equal stack, a Swap
    // onto another item, a Fill onto either: all go through the same rules below, the carried inventory's (EquipmentService::apply_move).
    const bool fill = event.event_type == static_cast<uint8_t>(Type::Fill);
    const bool move = event.event_type == static_cast<uint8_t>(Type::Move);
    const bool swap = event.event_type == static_cast<uint8_t>(Type::Swap);
    if (!fill && !move && !swap) return refuse(kInvalidEvent, "only a Fill, a Move or a Swap goes through a warehouse");  // an Add; a Remove with the deletes off (AOC_WAREHOUSE_DELETE=off)
    if (event.source.slots.size() != 1) return refuse(kInvalidEvent, "one slot to start from");
    struct Target { uint64_t storage; const aoc::protocol::emit::StorageSlotReference* slot; };
    std::vector<Target> targets;
    for (const auto& container : event.targets)
        for (const auto& slot : container.slots) targets.push_back({container.storage.ObjectId, &slot});
    // A Fill may name several slots (its target list: serve each in order); a Move and a Swap name one.
    if (targets.empty() || (!fill && targets.size() != 1)) return refuse(kInvalidEvent, "one slot to one slot");
    const auto& from_ref = event.source.slots[0];

    // An end of the move: a slot of one of the session's warehouse components, or a slot of the character's carried items.
    struct End {
        Component* wh = nullptr;
        std::optional<WarehouseLocation> at;
        uint32_t slot = 0;
    };
    using Kind = WarehouseLocation::Kind;
    const auto resolve = [&](uint64_t storage, uint32_t slot) -> std::optional<End> {
        if (auto* component = find(session, storage)) return End{component, std::nullopt, slot};
        if (const auto at = sink_.carried_location(client_key, storage, slot)) return End{nullptr, at, slot};
        return std::nullopt;
    };
    const auto source = resolve(event.source.storage.ObjectId, from_ref.slot);
    if (!source) return refuse(kInvalidContainer, "not a container of the character's");
    std::vector<End> to;
    for (const auto& target : targets) {
        const auto end = resolve(target.storage, target.slot->slot);
        if (!end) return refuse(kInvalidContainer, "not a container of the character's");
        to.push_back(*end);
    }
    const bool to_carried = !to[0].wh;
    for (const auto& end : to)
        if (!end.wh != to_carried) return refuse(kInvalidEvent, "targets in more than one kind of container");
    if (!source->wh && to_carried) return refuse(kInvalidContainer, "not a move through a warehouse");
    const auto created = [&](const End& end) { return !end.wh || end.wh->created; };
    if (!created(*source) || !std::all_of(to.begin(), to.end(), created)) return refuse(kInvalidContainer, "the container is not delivered");
    // The carried side must be the container the tab's items live in: plain items the backpack, resources a resource bag, the crate the cargo slot; two warehouse containers must be of one kind.
    const auto pairs = [&](const Component& component, const End& carried) {
        return component.kind == Component::Kind::CrateTab ? carried.at->kind == Kind::CargoHold
             : component.kind == Component::Kind::MaterialTab ? carried.at->kind == Kind::ResourceBag
                                                              : carried.at->kind == Kind::Backpack;
    };
    bool cargo = false;
    for (const auto* end : std::vector<const End*>{&*source, &to[0]}) cargo = cargo || (end->at && end->at->kind == Kind::CargoHold);
    if (source->wh) {
        for (const auto& end : to) {
            if (end.wh ? end.wh->kind != source->wh->kind : !pairs(*source->wh, end))
                return refuse(kInvalidContainer, "that container is not the one this tab pairs with");
        }
    } else {
        for (const auto& end : to)
            if (!pairs(*end.wh, *source)) return refuse(kInvalidContainer, "that container is not the one this tab pairs with");
    }
    // The crate's path (the crate tab and the cargo slot) is the whole-stack move to an empty slot it always was.
    if (cargo && (swap || to.size() != 1)) return refuse(kInvalidEvent, "the cargo slot takes a whole crate into an empty slot only");

    // The containers as they will stand (copied from the session on first touch, in the order they are touched: the source's difference is sent first) and the carried side's takes and puts.
    std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>> work;
    std::vector<Component*> order;
    const auto slots_of = [&](Component& component) -> std::map<uint32_t, aoc::items::ItemInstance>& {
        auto [at, fresh] = work.try_emplace(component.record, session.holding.containers[component.record]);
        if (fresh) order.push_back(&component);
        return at->second;
    };
    std::vector<CarriedTake> takes;
    std::vector<CarriedPut> puts;
    const auto read = [&](const End& end) -> std::optional<aoc::items::ItemInstance> {
        if (!end.wh) return sink_.carried(client_key, *end.at);
        auto& slots = slots_of(*end.wh);
        const auto at = slots.find(end.slot);
        return at == slots.end() ? std::nullopt : std::optional(at->second);
    };
    const auto limit_of = [&](const End& end, const aoc::items::ItemVariant& variant) {
        return std::max<uint32_t>(1, end.wh ? sink_.max_stack(variant, end.wh->modifiers) : sink_.carried_max_stack(client_key, *end.at, variant));
    };
    const auto accepts = [&](const Component& component, const aoc::items::ItemInstance& item) {
        return component.kind == Component::Kind::CrateTab || sink_.is_resource(item.variant) == (component.kind == Component::Kind::MaterialTab);
    };

    const auto first = read(*source);
    if (!first || first->id != from_ref.instance_id) return refuse(kNoItemInSlot, "no such item where it was said to be");
    const aoc::items::ItemInstance moving = *first;
    if (from_ref.quantity == 0 || from_ref.quantity > moving.quantity) return refuse(kInvalidEvent, "no such quantity in the stack");
    if (cargo && from_ref.quantity != moving.quantity) return refuse(kInvalidEvent, "only a whole stack goes through the cargo slot");
    if (source->wh && !accepts(*source->wh, moving)) return refuse(kInvalidItem, "the container does not take that kind of item");
    std::set<std::pair<uint64_t, uint32_t>> named;
    for (size_t i = 0; i < to.size(); ++i) {
        const auto& end = to[i];
        if (!named.emplace(targets[i].storage, end.slot).second) return refuse(kInvalidEvent, "a slot named twice");
        if (end.wh && end.slot >= shown_capacity(session, *end.wh)) return refuse(kInvalidSlot, "the slot is past the container");
        // Past a chunk's own slots lie only what migration 201 merged from every node: those slots empty, nothing new is dropped onto a free one.
        if (end.wh && end.slot >= end.wh->capacity && !session.holding.containers[end.wh->record].contains(end.slot))
            return refuse(kInvalidSlot, "the slot is past the container");
        if (end.wh && !accepts(*end.wh, moving)) return refuse(kInvalidItem, "the container does not take that kind of item");
        if (end.wh == source->wh && end.slot == source->slot && end.wh) return refuse(kInvalidSlot, "the item is dropped where it lies");
    }

    uint32_t moved = 0;
    if (swap) {
        // The drop on an occupied slot that cannot merge: the two exchange places, each keeping its instance (the carried path names the target's instance in the target slot too).
        const auto& end = to[0];
        const auto other = read(end);
        if (!other || other->id != targets[0].slot->instance_id) return refuse(kNoItemInSlot, "no such item where it was said to be");
        if (moving.quantity > limit_of(end, moving.variant) || other->quantity > limit_of(*source, other->variant))
            return refuse(kInvalidSlot, "the stack does not fit where it was dropped");
        if (source->wh && !accepts(*source->wh, *other)) return refuse(kInvalidItem, "the container does not take that kind of item");
        const auto put_in = [&](const End& at, const aoc::items::ItemInstance& leaving, const aoc::items::ItemInstance& arriving) {
            if (at.wh) {
                slots_of(*at.wh)[at.slot] = arriving;
            } else {
                takes.push_back({*at.at, leaving.id, leaving.quantity});
                puts.push_back({*at.at, arriving, ""});
            }
        };
        put_in(*source, moving, *other);
        put_in(end, *other, moving);
        moved = moving.quantity;
    } else {
        // Where the stack goes, target by target: an empty slot takes up to the container's limit, an equal stack (same rarity tier, another instance) what it has room for, anything else refuses.
        // One target caps and the rest stays at the source (EquipmentService::apply_move); several targets must take it whole.
        struct Placement { size_t target; uint32_t quantity; bool onto; std::string onto_id; };
        std::vector<Placement> placements;
        uint32_t remaining = from_ref.quantity;
        for (size_t i = 0; i < to.size() && remaining; ++i) {
            const auto held = read(to[i]);
            const uint32_t limit = limit_of(to[i], moving.variant);
            uint32_t room = limit;
            if (held) {
                if (cargo || held->id == moving.id || !aoc::items::CharacterInventory::same_stack(*held, moving, items_))
                    return refuse(kInvalidSlot, "the slot is taken");
                room = held->quantity < limit ? limit - held->quantity : 0;
            }
            const uint32_t quantity = std::min(remaining, room);
            if (!quantity) {
                if (to.size() == 1) return refuse(kInvalidSlot, "the stack is full");
                continue;
            }
            placements.push_back({i, quantity, held.has_value(), held ? held->id : std::string{}});
            remaining -= quantity;
        }
        if (placements.empty()) return refuse(kInvalidSlot, "nothing fits where it was dropped");
        if (to.size() > 1 && remaining) return refuse(kInvalidSlot, "the stack does not fit the slots named");
        moved = from_ref.quantity - remaining;
        bool kept_id = false;
        for (const auto& placement : placements) {
            const auto& end = to[placement.target];
            auto part = moving;
            part.quantity = placement.quantity;
            // The first new stack of a whole move keeps the instance; a part is a new instance (the source keeps its own).
            if (!placement.onto) {
                if (moved == moving.quantity && !kept_id) kept_id = true;
                else part.id = sink_.new_instance_id();
            }
            if (end.wh) {
                if (placement.onto) slots_of(*end.wh).at(end.slot).quantity += placement.quantity;
                else slots_of(*end.wh)[end.slot] = part;
            } else {
                puts.push_back({*end.at, part, placement.onto_id});
            }
        }
        if (source->wh) {
            auto& slots = slots_of(*source->wh);
            if (moved == moving.quantity) slots.erase(source->slot);
            else slots.at(source->slot).quantity -= moved;
        } else {
            takes.push_back({*source->at, moving.id, moved});
        }
    }

    std::vector<WarehouseWrite> writes;
    std::vector<std::pair<Component*, std::map<uint32_t, aoc::items::ItemInstance>>> changed;  // the container as it was, for the diff
    for (auto* component : order)
        if (work.at(component->record) != session.holding.containers[component->record]) {
            writes.push_back({component->store, component->record, work.at(component->record)});
            changed.emplace_back(component, session.holding.containers[component->record]);
        }
    switch (sink_.commit(client_key, takes, puts, writes)) {
        case Commit::Done: break;
        case Commit::Failed:
            return puts.empty() ? refuse(kFailed, "the move could not be stored") : refuse(kInvalidSlot, "the item does not fit where it was dropped");
        case Commit::Unknown:
            // It may have committed: the session's copy of the containers is the state BEFORE the move, the very copy the next move would write whole containers from. Forgotten, as Pack Crates does after a
            // transaction in doubt: the next event is refused ("the window is not open") until the window is opened again and reads what the database holds.
            spdlog::error("[Warehouse] {}'s move ENDED IN DOUBT: it may have committed; the window's copy of the containers is forgotten and the window must be opened again", client_key);
            refuse(kFailed, "the outcome of the move is unknown");
            sessions_.erase(it);
            return;
    }
    for (const auto& write : writes) session.holding.containers[write.container] = write.slots;
    const char* verb = swap ? "swaps" : !source->wh ? "deposits" : to_carried ? "withdraws" : "moves";
    spdlog::info("[Warehouse] {} {} {} ({:#x} x{}) from slot {}{} to slot {}{}", client_key, verb, moving.id.substr(0, 8), moving.variant.item_id, moved, source->slot,
                 source->wh ? fmt::format(" of {:#x}", source->wh->record) : "", targets[0].slot->slot,
                 to.size() > 1 ? fmt::format(" and {} more", to.size() - 1) : "");

    // The warehouse side's 236 (no loot toast) from each container's difference, the carried side's from the inventory change. Retail's order is the Remove before the Add:
    // a deposit sends the carried Remove first (f77, f79), a withdrawal the warehouse's first (f110, f112); the answers inside the warehouse and for a swap are inferred from the same diff.
    const auto instigating = event.instigating_client;
    const auto warehouse_events = [&] {
        for (const auto& [component, before] : changed) {
            std::vector<ItemStorageEventWire> events;
            try {
                events = StorageEventReplies::container_events(guid_of(component->guid), before, work.at(component->record), instigating);
            } catch (const std::exception& ex) {
                spdlog::warn("[Warehouse] A change of {:#x} cannot be described as storage events: {}; the payload goes again", component->record, ex.what());
                send_payload(client_key, session, *component);
                continue;
            }
            for (const auto& wire : events)
                if (const auto encoded = ItemStorageEventCodec::try_encode(wire))
                    sink_.send_controller_rpc(client_key, kClientReceiveStorageEvent, *encoded);
        }
    };
    const bool carried_changed = !takes.empty() || !puts.empty();
    if (!source->wh) {
        sink_.send_inventory_events(client_key, instigating);
        warehouse_events();
    } else {
        warehouse_events();
        if (carried_changed) sink_.send_inventory_events(client_key, instigating);
    }
}

void WarehouseService::resend_named(const std::string& client_key, const ItemStorageEventWire& event) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.open) return;
    std::set<uint64_t> sent;
    const auto resend = [&](uint64_t storage) {
        if (const auto* component = find(it->second, storage); component && component->created && sent.insert(component->guid).second)
            send_payload(client_key, it->second, *component);
    };
    resend(event.source.storage.ObjectId);
    for (const auto& target : event.targets) resend(target.storage.ObjectId);
}

void WarehouseService::delete_stored(const std::string& client_key, Session& session, const ItemStorageEventWire& event,
                                     const std::function<void(uint8_t, const char*)>& refuse) {
    // The client's one Remove builder (protocol-ref: UTetrisResourceContainer::HandleDeleteItem's for a material or crate tab, UInventory::DeleteItem's for the backpack) names no
    // source -- storage 0, no slots -- and the container the stack leaves as its one target: one slot reference with the slot, the WHOLE stack's Quantity and the instance. Retail's
    // two captured deletes (aoc_inventory_DELETE_item pkt109, inventory_management_deletion pkt241) are that shape.
    if (event.source.storage.ObjectId || !event.source.slots.empty() || event.targets.size() != 1 || event.targets[0].slots.size() != 1)
        return refuse(kInvalidEvent, "a Remove names the one slot it empties as its one target, and no source");
    auto* component = find(session, event.targets[0].storage.ObjectId);
    if (!component) return refuse(kInvalidContainer, "not a container of the character's");
    if (!component->created) return refuse(kInvalidContainer, "the container is not delivered");
    const auto& leaving = event.targets[0].slots[0];
    const auto before = session.holding.containers[component->record];
    const auto at = before.find(leaving.slot);
    if (at == before.end() || at->second.id != leaving.instance_id) return refuse(kNoItemInSlot, "no such item where it was said to be");
    // A crate is not deleted while the character's Caravan Master window is open: THE USER'S DECISION OF 2026-10-30 ("Refuse it"), not retail's -- no capture shows it. A Pack
    // Crates drag in that window that does not land ends in "Delete <crate>?" on the crate tab (docs/caravans-master.md A.9), and accepting it sends this Remove. Refused while
    // the Caravan Master's own record says the window is open (`caravan_window`: until its 438, the connection's end or another window) AND this warehouse window is the one its
    // Storage button offered (`Offer::caravan`): a clerk's 206 replaces that offer and a walk-away takes it back (settle_warehouse -> withdraw), so the refusal ends with the window.
    if (crate_guard_ && (component->kind == Component::Kind::CrateTab || sink_.carried_on_back(at->second.variant)) && session.offered && session.offered->caravan)
        if (const auto caravan = sink_.caravan_window(client_key))
            return refuse(kInvalidEvent, fmt::format("a crate is not deleted while the Caravan Master's window of node {:#x} is open (AOC_WAREHOUSE_CRATE_DELETE=guarded: "
                                                     "the user's rule, not retail's)", *caravan).c_str());
    // The whole stack. 0 is taken for the whole stack, as EquipmentService::destroy_item takes it. A smaller count would be a split and then a removal (the client never asks for
    // one: its builder writes FItemInstance::Quantity); a larger one is a stale stack. Both are refused, as the carried delete refuses them.
    if (leaving.quantity && leaving.quantity != at->second.quantity) return refuse(kInvalidEvent, "the count is not the stack's");
    const auto removed = at->second;
    auto after = before;
    after.erase(leaving.slot);
    // One container written in a transaction of its own (warehouse_commit: no carried take or put). WarehouseStore::write_containers deletes the container's rows and inserts the
    // rest; the item registry's own trigger drops the instance's row.
    const std::vector<WarehouseWrite> writes{WarehouseWrite{component->store, component->record, after}};
    switch (sink_.commit(client_key, {}, {}, writes)) {
        case Commit::Done: break;
        case Commit::Failed: return refuse(kFailed, "the delete could not be stored");
        case Commit::Unknown:
            // It may have committed: the session's copy is the container BEFORE the delete, the copy the next move would write whole containers from. Forgotten, as a move in doubt
            // forgets it; nothing is sent (a payload from that copy could show a stack the database no longer holds).
            spdlog::error("[Warehouse] {}'s delete of {} from slot {} of {:#x} ENDED IN DOUBT: it may have committed; the window's copy of the containers is forgotten and the window "
                          "must be opened again", client_key, removed.id.substr(0, 8), leaving.slot, component->record);
            sessions_.erase(client_key);
            return;
    }
    session.holding.containers[component->record] = after;
    spdlog::info("[Warehouse] {} deletes {} ({:#x} x{}) from slot {} of {:#x}", client_key, removed.id.substr(0, 8), removed.variant.item_id, removed.quantity,
                 leaving.slot, component->record);
    // The answer: the container's own difference, ONE Remove -- the stack as it was in ItemData, the slot reference (slot, quantity, instance), no source, status 14 -- with the
    // "Removed" toast, as retail answers its deletes (pkt114 / pkt245: the request bit for bit plus the toast). INFERRED for a warehouse container: no capture deletes from one.
    std::vector<ItemStorageEventWire> events;
    try {
        events = StorageEventReplies::container_events(guid_of(component->guid), before, after, event.instigating_client);
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The delete from {:#x} cannot be described as a storage event: {}; the payload goes again", component->record, ex.what());
        send_payload(client_key, session, *component);
        return;
    }
    if (events.empty()) send_payload(client_key, session, *component);
    for (auto& wire : events) {
        if (wire.item)
            if (auto toast = sink_.removed_toast(*wire.item)) wire.loot = std::move(*toast);
        if (const auto encoded = ItemStorageEventCodec::try_encode(wire))
            sink_.send_controller_rpc(client_key, kClientReceiveStorageEvent, *encoded);
        else
            send_payload(client_key, session, *component);
    }
}

bool WarehouseService::on_purchase(const std::string& client_key, int64_t record, bool chunk) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.open) return false;
    if (it->second.remote) {
        spdlog::info("[Warehouse] {} buys storage in a remote, read-only window; refused", client_key);
        return false;
    }
    auto& session = it->second;
    // A freehold's chest buys nothing (Alpha-2 update notes, 2025-01-30: "When accessing storage from a Freehold, characters should no longer be able to purchase material tabs and item chunks").
    // The client's UI does not stop a 754 / 755: its buttons follow the 239 (summary_of), which offers none here; a forged one is refused. A word the client shows is needed: General (0) is skipped.
    if (session.window.area == WarehouseComponentCodec::kAreaFreehold) {
        spdlog::info("[Warehouse] {} buys {:#x} in a freehold's storage window; refused: a freehold's storage sells no tab or chunk", client_key, static_cast<uint64_t>(record));
        report(client_key, kErrorInvalidLocation);
        return false;
    }
    const auto& site = session.site;
    const auto id = static_cast<uint64_t>(record);
    const aoc::world::WarehouseGate* gate = nullptr;
    const std::vector<aoc::world::WarehouseCost>* costs = nullptr;
    const std::string* name = nullptr;
    if (chunk) {
        for (const auto* c : catalog_.chunks_of(site.item_chunks_def))
            if (c->id == id) { gate = &c->gate; costs = &c->costs; name = &c->name; }
    } else if (const auto* def = catalog_.storage_def(site.resource_def)) {
        if (std::find(def->tabs.begin(), def->tabs.end(), id) != def->tabs.end())
            if (const auto* tab = catalog_.tab(id); tab && !tab->crates) { gate = &tab->gate; costs = &tab->costs; name = &tab->name; }
    }
    if (!gate) {
        spdlog::info("[Warehouse] {} buys {:#x}, which {} does not list", client_key, id, site.name);
        report(client_key, kErrorNoContainer);
        return false;
    }
    const auto& unlocked = session.holding.unlocked;
    if (costs->empty() || std::find(unlocked.begin(), unlocked.end(), id) != unlocked.end()) {
        report(client_key, kErrorAlreadyOwned);
        return false;
    }
    session.viewer = viewer_of(client_key, static_cast<uint64_t>(session.gate_node));
    if (!WarehouseCatalog::available(*gate, session.viewer)) {
        // Which term failed (for a citizen entry, the rank asked for and held): the 239 did not offer it, or the window was opened before the
        // character's standing fell. Retail's code for a gated purchase is not captured; InvalidLocation is this server's.
        spdlog::info("[Warehouse] {} buys {} {} ({:#x}), which {}", client_key, chunk ? "chunk" : "tab", *name, id,
                     why_shut(*gate, session.viewer));
        report(client_key, kErrorInvalidLocation);
        return false;
    }
    int64_t gold = 0;
    for (const auto& cost : *costs) {
        if (cost.currency != WarehouseCatalog::kGold) {
            spdlog::info("[Warehouse] {:#x} costs a currency {:#x} this server does not charge", id, cost.currency);
            report(client_key, kErrorGeneral);
            return false;
        }
        gold += cost.value;
    }
    const int64_t copper = gold * WarehouseCatalog::kCopperPerGold;
    if (sink_.copper(client_key) < copper) {
        report(client_key, kErrorInsufficientCurrency);
        return false;
    }
    // Preflight component GUID availability before charging gold and persisting the unlock (#1971).
    if (!sink_.can_mint_component(client_key)) {
        spdlog::warn("[Warehouse] {} cannot buy {} {:#x}: no component GUID left", client_key,
                     chunk ? "chunk" : "tab", id);
        report(client_key, kErrorGeneral);
        return false;
    }
    // The unlock and the charge are one transaction (sink_.purchase): neither is stored without the other. A chunk is the character's at every clerk once bought
    // (WarehouseStore::kGlobalItems), its gate judged here, at the clerk it is bought from; a tab is the node's.
    switch (sink_.purchase(client_key, chunk ? WarehouseStore::kGlobalItems : site.id, id, copper, gold)) {
        case IWarehouseSink::Purchase::Done: break;
        case IWarehouseSink::Purchase::NoFunds: report(client_key, kErrorInsufficientCurrency); return false;
        case IWarehouseSink::Purchase::Failed: report(client_key, kErrorDatabase); return false;
    }
    session.holding.unlocked.push_back(id);
    Owned owned;
    if (!owned_components(client_key, session, owned)) return false;
    const auto player = sink_.player_guid(client_key);
    WarehouseComponentDelivery delivery;
    const auto lists = WarehouseComponentCodec::lists_for(session.window.area);
    const auto& group = chunk ? owned.chunks : owned.tabs;
    for (size_t i = 0; i < group.size(); ++i) {
        auto* component = group[i];
        if (component->created) continue;
        if (chunk) {
            delivery.chunks.push_back({component->guid, {player, static_cast<int64_t>(component->record)}});
        } else {
            delivery.tabs.push_back({component->guid, tab_wire(session, *component, player)});
        }
        // The array's new size and the element that changed (expand_storage_material f133: size 2, element 2).
        OwnerInfoCodec::ContainerList list;
        list.size = static_cast<uint16_t>(group.size());
        list.changed.push_back({static_cast<uint32_t>(i + 1), guid_of(component->guid)});
        if (const auto target = chunk ? lists.items : lists.resource) delivery.lists.*target = list;
    }
    if (!sink_.send_components(client_key, delivery)) return false;
    for (auto* component : group) component->created = true;
    mark_listed(session, owned);  // the bought one joins the list a Claim to Warehouse lands in
    spdlog::info("[Warehouse] {} buys {} {:#x} for {} Gold", client_key, chunk ? "chunk" : "tab", id, gold);
    return true;
}

bool WarehouseService::on_specialize(const std::string& client_key, const aoc::protocol::emit::WarehouseSpecialize& request) {
    const auto it = sessions_.find(client_key);
    // The client sends it for a General tab only (protocol-ref), from the open window.
    if (it == sessions_.end() || !it->second.open || it->second.remote || request.storage_type != 0) {
        spdlog::info("[Warehouse] {} specializes a tab with no window open for it (storage type {}); ignored", client_key, request.storage_type);
        return false;
    }
    auto& session = it->second;
    // A kind is stored per character, node and tab (migration 100): a freehold's own window (area 2) has no node, and nothing shows a freehold's tab
    // specialized (docs/warehouse.md section 10).
    if (session.window.area != WarehouseComponentCodec::kAreaNode) {
        spdlog::info("[Warehouse] {} specializes a tab of an area-{} window; only a node's tabs are specialized", client_key, static_cast<int>(session.window.area));
        report(client_key, kErrorGeneral);
        return false;
    }
    const auto* node = catalog_.node(static_cast<uint64_t>(session.window.record));
    const auto* kind = catalog_.specialized_tab(static_cast<uint64_t>(request.record));
    if (!node || !kind) {
        spdlog::info("[Warehouse] {} specializes a tab to {:#x}, which is no kind this server knows", client_key, static_cast<uint64_t>(request.record));
        report(client_key, kErrorGeneral);
        return false;
    }
    // The client's WarehouseIndex is the tab's ResourceStorageComponentIndex; the base tab leaves it at its default -1 (protocol notes:44-47), which is tab 0.
    const int32_t index = std::max<int32_t>(request.index, 0);
    Component* tab = nullptr;
    int matches = 0;
    for (auto& [key, component] : session.components)
        if (in_window(session, key) && component.created && component.kind == Component::Kind::MaterialTab && component.index == index) {
            tab = &component;
            ++matches;
        }
    if (matches != 1) {
        spdlog::info("[Warehouse] {} specializes the tab at index {}, which {} of the window's tabs has", client_key, index, matches);
        report(client_key, kErrorNoContainer);
        return false;
    }
    if (tab->specialized == kind->id) return true;  // the client's list leaves the current kind out (protocol-ref); nothing to change
    const auto held = session.holding.containers.find(tab->record);
    if (held != session.holding.containers.end() && !held->second.empty()) {
        report(client_key, kErrorContainerNotEmpty);
        return false;
    }
    // What the reply needs, taken before anything is written: nothing in it depends on the new GUID, and a failure here leaves the session and the store as they were.
    Owned owned;
    const auto at = owned_components(client_key, session, owned) ? std::find(owned.tabs.begin(), owned.tabs.end(), tab) : owned.tabs.end();
    if (at == owned.tabs.end()) {
        report(client_key, kErrorGeneral);
        return false;
    }
    if (!sink_.can_mint_component(client_key)) {
        spdlog::warn("[Warehouse] No component GUID left for {}; cannot specialize tab", client_key);
        report(client_key, kErrorGeneral);
        return false;
    }
    switch (sink_.specialize(client_key, node->id, tab->record, kind->id)) {
        case IWarehouseSink::Specialize::Done: break;
        case IWarehouseSink::Specialize::NotEmpty: report(client_key, kErrorContainerNotEmpty); return false;
        case IWarehouseSink::Specialize::Failed: report(client_key, kErrorDatabase); return false;
    }
    // ponytail: 64 component GUIDs per connection (kWarehouseComponentSlots), each specialization takes one, minted only once the store holds the kind; recycling the destroyed ones is the way out if it bites.
    const auto guid = sink_.mint_component(client_key);
    if (!guid) {
        spdlog::warn("[Warehouse] No component GUID left for {}; the tab keeps its shape until the next window", client_key);
        report(client_key, kErrorGeneral);
        return false;
    }
    session.holding.specialized[tab->record] = kind->id;  // stored: the next session builds the tab in this shape, whatever happens to this one
    // The tab is a new component of the kind's grid and modifiers: the client redraws a header only for a NEW component (protocol-ref), so the old one is destroyed and the new one created, INFERRED order as the bags' swap
    // (docs/warehouse.md "Specialization").
    const uint64_t old_guid = tab->guid;
    tab->guid = guid;
    tab->specialized = kind->id;
    tab->columns = kind->columns;
    tab->rows = kind->rows;
    tab->capacity = kind->columns * kind->rows;
    tab->modifiers = kind->modifiers;
    WarehouseComponentDelivery delivery;
    delivery.destroyed.push_back(old_guid);
    delivery.tabs.push_back({tab->guid, tab_wire(session, *tab, sink_.player_guid(client_key))});
    // The array's size and the one element that changed (the purchase's shape, expand_storage_material f133).
    OwnerInfoCodec::ContainerList list;
    list.size = static_cast<uint16_t>(owned.tabs.size());
    list.changed.push_back({static_cast<uint32_t>(at - owned.tabs.begin() + 1), guid_of(tab->guid)});
    delivery.lists.resource = list;
    if (!sink_.send_components(client_key, delivery)) return false;
    spdlog::info("[Warehouse] {} specializes tab {:#x} of {} to {} ({}x{}, {} stack modifier(s))", client_key, tab->record, node->name, kind->name, kind->columns, kind->rows, kind->modifiers.size());
    // The new component's payload, empty, with its Dimension; the client's 814 that follows its 941 is answered as ever (protocol-ref). INFERRED: the unsolicited 237.
    return send_payload(client_key, session, *tab);
}

std::optional<WarehouseService::ComponentView> WarehouseService::component(const std::string& client_key, uint64_t guid) const {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.open) return std::nullopt;
    const auto* found = find(it->second, guid);
    if (!found || !found->created) return std::nullopt;
    return ComponentView{static_cast<int64_t>(found->store), found->record, found->kind == Component::Kind::CrateTab, found->capacity};
}

void WarehouseService::adopt(const std::string& client_key, int64_t node, uint64_t record, std::map<uint32_t, aoc::items::ItemInstance> slots) {
    const auto it = sessions_.find(client_key);
    // A window listed by a processing station's F keeps its copy too: a Claim to Warehouse plans on it.
    if (it == sessions_.end() || !(it->second.open || it->second.listed) ||
        !(it->second.window == WarehouseId{WarehouseComponentCodec::kAreaNode, node}))
        return;
    it->second.holding.containers[record] = std::move(slots);
}

void WarehouseService::adopt_and_refresh(const std::string& client_key, uint64_t store_node, uint64_t record,
                                         std::map<uint32_t, aoc::items::ItemInstance> slots) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return;
    auto& session = it->second;
    const bool matches_window = store_node == WarehouseStore::kGlobalItems ||
        session.window == WarehouseId{WarehouseComponentCodec::kAreaNode, static_cast<int64_t>(store_node)};
    if (!matches_window) return;
    session.holding.containers[record] = std::move(slots);
    for (const auto& [key, component] : session.components)
        if (in_window(session, key) && component.created && component.store == store_node && component.record == record)
            send_payload(client_key, session, component);
}

void WarehouseService::on_close(const std::string& client_key) {
    const auto it = sessions_.find(client_key);
    // Only the clerk's window closes: a 440 never ends a processing station's listing, which has no window.
    if (it == sessions_.end() || !it->second.open) return;
    it->second.open = false;
    end_listing(client_key, it->second);
}

void WarehouseService::end_listing(const std::string& client_key, Session& session, std::optional<uint8_t> next_area) {
    session.listed = false;  // the lists go empty below, as the client's do
    session.listed_tabs.clear();
    session.listed_chunks.clear();
    session.station_at.reset();
    WarehouseComponentDelivery delivery;
    bool tabs = false, crates = false, chunks = false;
    for (auto& [key, component] : session.components) {
        if (!in_window(session, key) || !component.created) continue;
        if (component.kind == Component::Kind::Chunk) { chunks = true; continue; }
        (component.kind == Component::Kind::CrateTab ? crates : tabs) = true;
        if (!component.read_only) delivery.read_only.push_back({component.guid, true});
        component.read_only = true;
    }
    // The listing ends as a closed window's: every list empty (put_crate f188, both size 0), every tab read-only (bReadOnly 1).
    const auto lists = WarehouseComponentCodec::lists_for(session.window.area);
    if (tabs && lists.resource) delivery.lists.*lists.resource = OwnerInfoCodec::ContainerList{};
    if (tabs && lists.resource_also) delivery.lists.*lists.resource_also = OwnerInfoCodec::ContainerList{};
    if (crates && lists.crates) delivery.lists.*lists.crates = OwnerInfoCodec::ContainerList{};
    if (chunks && lists.items) delivery.lists.*lists.items = OwnerInfoCodec::ContainerList{};
    // 73 / 74 are emptied when the visit sent them, not by the kinds of tab the window held: a node with no crate def still sent 74 for the other nodes.
    // A switch keeps those the next window's area carries too, for its visit to replace: the client's sidebar redraw (HandleResourceContainersChanged
    // protocol-ref, HandleCargoContainersChanged protocol-ref) clears the button group (RemoveAll -> protocol-ref sets SelectedButtonIndex, +0x178, to -1),
    // rebuilds it and selects the index it saved before, or row 0 when that index names no row; a redraw over an empty list leaves -1 for the next one.
    // An estate window carries no 74, so a node's 74 still ends at the switch back to the estate.
    const auto next = next_area ? WarehouseComponentCodec::lists_for(*next_area) : aoc::protocol::emit::AreaLists{};
    const bool keep_materials = lists.material_ids && next.material_ids == lists.material_ids;
    const bool keep_crates = lists.crate_ids && next.crate_ids == lists.crate_ids;
    if ((tabs || session.sent_material_ids) && lists.material_ids && !keep_materials) delivery.lists.*lists.material_ids = OwnerInfoCodec::WarehouseIdList{};
    if ((crates || session.sent_crate_ids) && lists.crate_ids && !keep_crates) delivery.lists.*lists.crate_ids = OwnerInfoCodec::WarehouseIdList{};
    session.sent_material_ids = keep_materials && session.sent_material_ids;
    session.sent_crate_ids = keep_crates && session.sent_crate_ids;
    sink_.send_components(client_key, delivery);
}

WarehouseService::StationListing WarehouseService::list_at_station(const std::string& client_key, int64_t node, const std::array<double, 3>& at) {
    auto& session = sessions_[client_key];
    const WarehouseId id{WarehouseComponentCodec::kAreaNode, node};
    // The clerk's window is open: its lists stand, whichever node it serves -- retail's 842 handler claims into the ActiveComponents the pawn
    // holds (protocol-ref), and walking away from the clerk takes its window back (settle_warehouse).
    if (session.open) return session.window == id ? StationListing::Already : StationListing::ClerkOpen;
    // Listed already: the tabs made writable again where the walk-away made them read-only, and nothing else (six captures: an 18-bit bReadOnly 0
    // on each tab, no OwnerInfo, no payload; research-captures 5.5). Nothing read.
    if (session.listed && session.window == id) {
        WarehouseComponentDelivery delivery;
        for (const auto& [key, component] : session.components)
            if (in_window(session, key) && component.created && component.kind != Component::Kind::Chunk && component.read_only)
                delivery.read_only.push_back({component.guid, false});
        if (!delivery.read_only.empty()) {
            if (!sink_.send_components(client_key, delivery)) return StationListing::NotSent;
            for (auto& [key, component] : session.components)
                if (in_window(session, key) && component.kind != Component::Kind::Chunk) component.read_only = false;
        }
        session.station_at = at;
        return StationListing::Already;
    }
    // A station of this node that cannot list it, over a listing of another node the client still holds: that listing ends (its lists emptied, as
    // a clerk's close empties them), so the client's fit locks Warehouse here and nothing claimed at this station is planned into the other node.
    // OURS: retail's station F always lists its node's (R6), and a node with stations and no warehouse, or a read that fails, is not captured.
    const auto cannot_list = [&](StationListing why) {
        if (session.listed) end_listing(client_key, session);
        return why;
    };
    const auto site = site_of(id);
    if (!site || (!site->resource_def && !site->item_chunks_def)) return cannot_list(StationListing::NoWarehouse);
    // What the database holds is read before anything of the session changes, as a visit reads it: a claim plans on this copy and writes
    // whole containers from it (WarehouseStore::replace_container refuses a copy that is not the stored rows).
    auto held = read_holding(client_key, *site);
    if (!held) return cannot_list(StationListing::Unread);
    session.listed = false;  // until the new lists are on the client
    session.window = id;
    session.site = *site;
    session.gate_node = node;
    session.remote = false;  // a station lists its own node's warehouse, writable; a remote view closed before may have left this set
    session.viewer = viewer_of(client_key, static_cast<uint64_t>(node));
    session.holding = std::move(*held);
    Owned owned;
    if (!owned_components(client_key, session, owned)) return StationListing::NotSent;
    // The containers the client was given in an earlier listing of this node: its copy of their payload may be older than the holding read now,
    // and its fit reads it (Fit protocol-ref). A new component's payload goes out on the client's own 177 (ranger pkt117), as at a visit.
    std::vector<const Component*> known;
    for (const auto* group : {&owned.tabs, &owned.chunks})
        for (const auto* component : *group)
            if (component->created) known.push_back(component);
    if (!sink_.send_components(client_key, listing(session, owned, sink_.player_guid(client_key), false))) return StationListing::NotSent;
    for (auto* group : {&owned.tabs, &owned.crates, &owned.chunks})
        for (auto* component : *group) {
            component->created = true;
            component->read_only = false;
        }
    mark_listed(session, owned);
    session.station_at = at;
    for (const auto* component : known) send_payload(client_key, session, *component);
    return StationListing::Listed;
}

std::optional<std::array<double, 3>> WarehouseService::station_of(const std::string& client_key) const {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || it->second.open || !it->second.listed) return std::nullopt;
    return it->second.station_at;
}

void WarehouseService::leave_station(const std::string& client_key) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.station_at) return;
    auto& session = it->second;
    session.station_at.reset();
    if (session.open) return;  // the clerk's window has it now
    // bReadOnly 1 on the tabs and the crate tab, not the chunks, and the OwnerInfo lists left as they are (tank 175031 pkt690: 2.85 s after the
    // last 299, no client RPC before it).
    WarehouseComponentDelivery delivery;
    for (const auto& [key, component] : session.components)
        if (in_window(session, key) && component.created && component.kind != Component::Kind::Chunk && !component.read_only)
            delivery.read_only.push_back({component.guid, true});
    if (delivery.read_only.empty() || !sink_.send_components(client_key, delivery)) return;
    for (auto& [key, component] : session.components)
        if (in_window(session, key) && component.created && component.kind != Component::Kind::Chunk) component.read_only = true;
}

WarehouseService::ClaimDeposit WarehouseService::plan_claim(const std::string& client_key, int64_t station_node,
                                                            const std::vector<aoc::items::ItemInstance>& stacks) {
    ClaimDeposit out;
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        out.why = "the character is Corrupted";
        return out;
    }
    const auto it = sessions_.find(client_key);
    // The client's fit reads the containers OwnerInfo lists and nothing else; with none listed its Warehouse button stays locked
    // ("Warehouse full or unavailable", HandleWarehouseButtonHovered protocol-ref).
    if (it == sessions_.end() || !it->second.listed ||
        (it->second.window.area != WarehouseComponentCodec::kAreaNode && it->second.window.area != WarehouseComponentCodec::kAreaFreehold)) {
        out.why = "no warehouse is listed for the connection";
        return out;
    }
    const auto& session = it->second;
    // Another node's window viewed remotely is read-only (docs/retail-remote-warehouse-view.md): nothing is claimed into it.
    if (session.remote) {
        out.why = fmt::format("the window open is node {:#x}'s, viewed remotely and read-only", static_cast<uint64_t>(session.window.record));
        return out;
    }
    // The station's node or nowhere: a station's F lists its own node's warehouse (R6), so a listing of another node here is one its F could not
    // replace -- and goods put into it would cross between nodes with no caravan. Only a Storage Clerk's window that is open stays the warehouse a
    // claim goes to, wherever it is: its components are what the client's fit read, and retail's 842 handler claims into them (protocol-ref, INFERRED).
    if (!session.open && session.window.record != station_node) {
        out.why = fmt::format("the warehouse listed is node {:#x}'s, not the station's node {:#x}'s", static_cast<uint64_t>(session.window.record),
                              static_cast<uint64_t>(station_node));
        return out;
    }
    out.node = session.gate_node;  // a chest's window: the node its estate is under, not the estate
    out.window = session.window;
    // OwnerInfo 69's tabs, in its order, but a member tab away from the citizen's node: the client counts a bIsMemberStorage tab only where its
    // AreaRecordGuid is the player's CitizenNodeGuid (category 3 of protocol-ref). Then 71's chunks.
    std::vector<const Component*> tabs, chunks;
    std::optional<bool> citizen;
    size_t members_skipped = 0;
    for (const auto& key : session.listed_tabs) {
        const auto found = session.components.find(key);
        if (found == session.components.end()) continue;
        const auto* record = catalog_.tab(found->second.record);
        if (record && record->member) {
            if (!citizen) citizen = sink_.citizen_of(client_key, static_cast<uint64_t>(out.node));
            if (!*citizen) {
                ++members_skipped;
                continue;
            }
        }
        tabs.push_back(&found->second);
    }
    for (const auto& key : session.listed_chunks)
        if (const auto found = session.components.find(key); found != session.components.end()) chunks.push_back(&found->second);
    const auto held_in = [&](uint64_t record) {
        const auto found = session.holding.containers.find(record);
        return found == session.holding.containers.end() ? std::map<uint32_t, aoc::items::ItemInstance>{} : found->second;
    };
    std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>> work;  // the containers as they will stand, copied on first touch
    const auto slots_of = [&](const Component& component) -> std::map<uint32_t, aoc::items::ItemInstance>& {
        auto found = work.find(component.record);
        if (found == work.end()) found = work.emplace(component.record, held_in(component.record)).first;
        return found->second;
    };
    const auto limit_of = [&](const Component& component, const aoc::items::ItemVariant& variant) {
        return std::max<uint32_t>(1, sink_.max_stack(variant, component.modifiers));
    };
    // An item's cells in a tab (FItemRecordBase.InventoryDimension, ItemDefinition::footprint): 1x1 for one the catalog does not know, or with no
    // catalog, as EquipmentService::footprint_of counts it.
    const auto footprint_of = [&](const aoc::items::ItemVariant& variant) -> aoc::items::ItemFootprint {
        if (items_) {
            try {
                return items_->at(variant.item_id).footprint;
            } catch (const std::invalid_argument&) {
            }
        }
        return {};
    };
    const auto refuse = [&](std::string why) {
        out.status = ClaimDeposit::Status::NoRoom;
        out.why = std::move(why);
        out.made.clear();
        out.placements.clear();
        out.order.clear();
        return out;
    };
    out.order.resize(stacks.size());
    size_t roll = 0;  // the stack being placed: its index in `stacks`, which is the ItemRoll's
    const auto place = [&](const Component& component, uint32_t slot, const aoc::items::ItemInstance& stack, uint32_t count, bool joined) {
        out.placements.push_back({stack.variant.item_id, stack.creation ? stack.creation->quality : 0, count, component.kind == Component::Kind::Chunk,
                                  component.record, slot, joined});
        auto& containers = out.order[roll];
        if (std::find(containers.begin(), containers.end(), component.guid) == containers.end()) containers.push_back(component.guid);
    };
    for (; roll < stacks.size(); ++roll) {
        const auto& stack = stacks[roll];
        if (!stack.quantity) continue;
        // A crate is the client's category 6, the equipment slot: never a warehouse's (protocol-ref). No processing recipe makes one.
        if (sink_.carried_on_back(stack.variant))
            return refuse(fmt::format("{:#x} x{} is a crate, which goes on the back and never into a warehouse", stack.variant.item_id, stack.quantity));
        // A resource goes to the material tabs, a plain item to the item chunks; never the crate tab (category 3 vs 2, crate filter protocol-ref).
        const bool resource = sink_.is_resource(stack.variant);
        const auto& to = resource ? tabs : chunks;
        uint32_t remaining = stack.quantity;
        // Pass 1: onto the equal stacks with room, container by container in list order, slot by slot (protocol-ref).
        for (const auto* component : to) {
            const auto limit = limit_of(*component, stack.variant);
            for (auto& [slot, held] : slots_of(*component)) {
                if (!remaining) break;
                if (held.quantity >= limit || !aoc::items::CharacterInventory::same_stack(held, stack, items_)) continue;
                const uint32_t share = std::min(remaining, limit - held.quantity);
                held.quantity += share;
                remaining -= share;
                out.made.emplace_back(held.id, share);
                place(*component, slot, stack, share, true);
            }
            if (!remaining) break;
        }
        // Pass 2: the first place, slot by slot ascending, container by container; the containers with the largest stack limit for the item first
        // (protocol-ref, INFERRED for an item whose stack its stats affect; for a processed good every tab's limit is the same, and the order is the
        // list's). A material tab is a grid (its Dimension, columns x rows): a stack takes a slot only where its whole footprint -- slot s is cell
        // (s % columns, s / columns), X cells to the right, Y down -- lies inside the grid on cells no stack covers, and the cells it takes count for
        // the next (the resource storage's finder protocol-ref and its GetFirstOpenSlot protocol-ref, which retail's 842 handler runs too). An item
        // chunk is a list: one slot a stack (protocol-ref).
        const auto footprint = footprint_of(stack.variant);
        auto order = to;
        std::stable_sort(order.begin(), order.end(), [&](const Component* a, const Component* b) {
            return limit_of(*a, stack.variant) > limit_of(*b, stack.variant);
        });
        for (const auto* component : order) {
            if (!remaining) break;
            const auto limit = limit_of(*component, stack.variant);
            auto& slots = slots_of(*component);
            std::optional<aoc::items::ResourceBagLayout> grid;
            if (component->kind != Component::Kind::Chunk && component->columns && component->rows) {
                try {
                    grid.emplace(aoc::items::ResourceBagDefinition{static_cast<double>(component->columns), static_cast<double>(component->rows)});
                } catch (const std::invalid_argument&) {
                    // A grid the layout refuses (over 64 cells a side; no tab in design/warehouses.json is) keeps the anchor rule.
                }
                // Every stored and planned stack's cells, those an earlier claim laid over each other too: the client's matrix counts them so.
                if (grid)
                    for (const auto& [at, held] : slots) grid->occupy(at, footprint_of(held.variant));
            }
            for (uint32_t slot = 0; slot < component->capacity && remaining; ++slot) {
                if (slots.contains(slot) || (grid && !grid->fits(slot, footprint))) continue;
                auto made = stack;
                made.id = sink_.new_instance_id();  // a fresh instance a stack (7 of 7 retail stacks; research-captures 3.3.4)
                made.quantity = std::min(remaining, limit);
                remaining -= made.quantity;
                out.made.emplace_back(made.id, made.quantity);
                place(*component, slot, made, made.quantity, false);
                if (grid) grid->occupy(slot, footprint);
                slots.emplace(slot, std::move(made));
            }
        }
        // All or nothing across the rolls, as the client's fit is: retail refuses the whole claim (protocol-ref).
        if (remaining)
            return refuse(fmt::format("{} of {:#x} x{} have no room in the {} listed {}{}", remaining, stack.variant.item_id, stack.quantity, to.size(),
                                      resource ? "tab(s)" : "chunk(s)",
                                      members_skipped && resource ? fmt::format(" ({} member tab(s) skipped: not a citizen here)", members_skipped) : std::string{}));
    }
    for (const auto* group : {&tabs, &chunks})
        for (const auto* component : *group) {
            const auto changed = work.find(component->record);
            if (changed == work.end()) continue;
            auto before = held_in(component->record);
            if (changed->second != before) out.changes.push_back({component->record, component->store, component->guid, std::move(before), changed->second});
        }
    out.status = ClaimDeposit::Status::Planned;
    return out;
}

void WarehouseService::adopt_claim(const std::string& client_key, const ClaimDeposit& deposit) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !(it->second.open || it->second.listed) || !(it->second.window == deposit.window)) return;
    for (const auto& change : deposit.changes) it->second.holding.containers[change.record] = change.after;
}

void WarehouseService::resend_payloads(const std::string& client_key, const ClaimDeposit& deposit) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return;
    for (const auto& change : deposit.changes)
        if (const auto* component = find(it->second, change.guid); component && component->created) send_payload(client_key, it->second, *component);
}

}  // namespace aoc::net::world_state
