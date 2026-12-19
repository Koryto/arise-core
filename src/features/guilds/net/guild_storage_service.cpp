#include "features/guilds/net/guild_storage_service.h"

#include "features/guilds/wire/guild_rpc_codec.h"
#include "items/inventory.h"
#include "items/resource_bag_layout.h"
#include "protocol/emit/guid_hex.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <stdexcept>

namespace aoc::guilds {

using aoc::net::world_state::CarriedPut;
using aoc::net::world_state::CarriedTake;
using aoc::net::world_state::Commit;
using aoc::net::world_state::WarehouseLocation;
using aoc::protocol::emit::GuidHex;
using aoc::protocol::emit::GuildRpcCodec;
using aoc::protocol::emit::GuildServiceEvent;
using aoc::protocol::emit::GuildStorageCodec;
using aoc::protocol::emit::GuildStorageRequest;

namespace {

/// EWarehouseArea::Node, FWarehouseId.Area of the 13 and the 104 (docs/warehouse.md).
constexpr uint8_t kAreaNode = 1;

bool guild_side(uint8_t location) { return location == kLocationGuildItemWarehouse || location == kLocationGuildResourceWarehouse; }

uint64_t container_of(const GuildStorageLayout& layout, uint8_t location) {
    return location == kLocationGuildItemWarehouse ? layout.item_chunk : layout.material_tab;
}
/// The slots the item chunk shows: the layout's, or more while the chunk still holds what migration 140 brought together from every node's chunk
/// past them. Those slots only empty: a drop onto a free one is refused in on_request.
uint32_t chunk_capacity(const GuildStorageLayout& layout, const StorageSlots& slots) {
    return slots.empty() ? layout.chunk_slots : std::max(layout.chunk_slots, slots.rbegin()->first + 1);
}

}  // namespace

std::optional<uint64_t> GuildStorageService::clerk_of(const std::string& client_key) const {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.offered) return std::nullopt;
    return it->second.clerk;
}

void GuildStorageService::withdraw(const std::string& client_key) {
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end()) return;
    it->second.open = false;
    it->second.offered.reset();
    it->second.clerk = 0;
}

const char* GuildStorageService::open_refusal(const std::string& client_key, uint64_t node) const {
    if (!catalog_.node(node)) return "that node has no guild storage definition";
    const auto who = sink_.character(client_key);
    if (!who) return "its character is not known";
    return registry_.guild_of(who->id) ? nullptr : "it is in no guild";
}

bool GuildStorageService::open_window(const std::string& client_key, uint64_t node, uint64_t clerk) {
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        spdlog::info("[GuildStorage] {} refused guild storage open: Corrupted", client_key);
        return false;
    }
    if (open_refusal(client_key, node)) return false;
    sessions_[client_key] = Session{node, 0, false, clerk};
    return sink_.send_controller_rpc(client_key, GuildRpcCodec::kControllerOpenGuildWarehouse, GuildRpcCodec::no_parameters());
}

GuildStorageService::Holding* GuildStorageService::holding(const std::string& guild, uint64_t node) {
    const auto key = std::make_pair(guild, node);
    if (const auto it = holdings_.find(key); it != holdings_.end()) return &it->second;
    auto loaded = sink_.load_containers(guild, node);
    if (!loaded) return nullptr;
    auto& held = holdings_[key];
    held.containers = std::move(*loaded);
    return &held;
}

bool GuildStorageService::is_empty(const Guid& guild) {
    const auto key = GuidHex::format(guild);
    for (const auto& [at, held] : holdings_)
        if (at.first == key)
            for (const auto& [record, slots] : held.containers)
                if (!slots.empty()) return false;
    return !sink_.guild_has_items(key);
}

void GuildStorageService::report(const std::string& client_key, GuildErrorType error) {
    sink_.send_component_rpc(client_key, GuildRpcCodec::kClientReportGuildError, GuildRpcCodec::report_error(error));
}

bool GuildStorageService::send_item_chunk(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout,
                                          Holding& held) {
    aoc::protocol::emit::GuildItemChunkPayload payload;
    payload.slots = held.containers[layout.item_chunk];
    payload.revision = held.revision;
    payload.chunk_record = static_cast<int64_t>(layout.item_chunk);
    payload.maximum_items = static_cast<int32_t>(chunk_capacity(layout, payload.slots));
    payload.guild = guild.guid;
    try {
        return sink_.send_pawn_rpc(client_key, GuildStorageCodec::kReceiveItemPayload, GuildStorageCodec::item_payload(payload));
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The item chunk of {} cannot be sent: {}", guild.name, ex.what());
        return false;
    }
}

bool GuildStorageService::send_material_tab(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout,
                                            Holding& held) {
    aoc::protocol::emit::GuildMaterialTabPayload payload;
    payload.slots = held.containers[layout.material_tab];
    payload.revision = held.revision;
    payload.tab_record = static_cast<int64_t>(layout.material_tab);
    payload.area = kAreaNode;
    payload.node = static_cast<int64_t>(layout.node);
    payload.guild = guild.guid;
    try {
        return sink_.send_pawn_rpc(client_key, GuildStorageCodec::kReceiveResourcePayload, GuildStorageCodec::resource_payload(payload));
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The material tab of {} cannot be sent: {}", guild.name, ex.what());
        return false;
    }
}

void GuildStorageService::on_open(const std::string& client_key, int64_t node) {
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    if (!who || !guild) return spdlog::info("[GuildStorage] {} opens a guild storage and is in no guild; ignored", client_key);
    auto& session = sessions_[client_key];
    const auto* layout = catalog_.node(static_cast<uint64_t>(node));
    if (!layout || !session.offered || *session.offered != layout->node) {
        spdlog::info("[GuildStorage] {} opens the guild storage of {:#x}, which no Guild Storage Clerk offered it; ignored", who->name, node);
        return;
    }
    if (!rank_permits(*guild, who->id, kPermissionViewBank)) {
        spdlog::info("[GuildStorage] {} may not view the storage of {} (its rank lacks bViewGuildBank)", who->name, guild->name);
        return report(client_key, GuildErrorType::NoGuildBankViewPermission);
    }
    const auto guild_key = GuidHex::format(guild->guid);
    auto* items = holding(guild_key, kGuildWideNode);
    auto* held = items ? holding(guild_key, layout->node) : nullptr;
    if (!held) return spdlog::warn("[GuildStorage] The storage of {} at {:#x} could not be read; not opened", guild->name, layout->node);
    session.node = layout->node;
    session.open = true;
    session.selected = layout->node;
    session.resource_nodes.clear();
    // Retail's order (open_guild_storage.pcap, pkt 132-152): 102, then 13 in the packet that ends it, then 104.
    if (!send_item_chunk(client_key, *guild, *layout, *items)) return;
    send_tabs(client_key, session);
    send_material_tab(client_key, *guild, *layout, *held);
    spdlog::info("[GuildStorage] {} opens the storage of {} at {:#x}: {} + {} items", who->name, guild->name, layout->node,
                 items->containers[layout->item_chunk].size(), held->containers[layout->material_tab].size());
}

bool GuildStorageService::send_tabs(const std::string& client_key, const Session& session) {
    std::vector<std::pair<uint8_t, int64_t>> tabs{{kAreaNode, static_cast<int64_t>(session.node)}};
    for (const auto node : session.resource_nodes) tabs.emplace_back(kAreaNode, static_cast<int64_t>(node));
    return sink_.send_component_rpc(client_key, GuildRpcCodec::kClientReceiveGuildResourceStorageTabs, GuildStorageCodec::tabs(tabs));
}

void GuildStorageService::on_open_resource(const std::string& client_key, int64_t node) {
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    if (!who || !guild) return spdlog::info("[GuildStorage] {} opens a guild resource storage and is in no guild; ignored", client_key);
    const auto it = sessions_.find(client_key);
    if (it == sessions_.end() || !it->second.open) {
        spdlog::info("[GuildStorage] {} opens the resource storage of {:#x} with no guild storage open; ignored", who->name, node);
        return;
    }
    auto& session = it->second;
    const auto* layout = catalog_.node(static_cast<uint64_t>(node));
    if (!layout) return spdlog::info("[GuildStorage] {} opens the resource storage of {:#x}, which has no guild storage; ignored", who->name, node);
    // The same right as the 169's: FGuildPermissionsSettings (client type layout) has no right of its own for another city.
    if (!rank_permits(*guild, who->id, kPermissionViewBank)) {
        spdlog::info("[GuildStorage] {} may not view the resource storage of {} (its rank lacks bViewGuildBank)", who->name, guild->name);
        session.open = false;
        return report(client_key, GuildErrorType::NoGuildBankViewPermission);
    }
    // docs/guilds.md "What the guild has": one storage per guild and node, read once and kept (the same cache as 169 and 810).
    auto* held = holding(GuidHex::format(guild->guid), layout->node);
    if (!held) return spdlog::warn("[GuildStorage] The storage of {} at {:#x} could not be read; not opened", guild->name, layout->node);
    session.selected = layout->node;
    if (layout->node != session.node &&
        std::find(session.resource_nodes.begin(), session.resource_nodes.end(), layout->node) == session.resource_nodes.end())
        session.resource_nodes.push_back(layout->node);
    send_tabs(client_key, session);
    send_material_tab(client_key, *guild, *layout, *held);
    spdlog::info("[GuildStorage] {} opens the resource storage of {} at {:#x} from {:#x}: {} items", who->name, guild->name, layout->node,
                 session.node, held->containers[layout->material_tab].size());
}

void GuildStorageService::on_ledger_request(const std::string& client_key) {
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    const auto it = sessions_.find(client_key);
    if (!who || !guild || it == sessions_.end() || !it->second.open)
        return spdlog::info("[GuildStorage] {} asks for a ledger with no guild storage open; ignored", client_key);
    aoc::protocol::emit::GuildLedgerPayload payload;
    payload.guild = guild->guid;
    payload.available = true;
    payload.has_permission = rank_permits(*guild, who->id, kPermissionViewLedger);
    if (payload.has_permission) {
        const auto key = GuidHex::format(guild->guid);
        auto cached = ledgers_.find(key);
        if (cached == ledgers_.end()) {
            auto loaded = sink_.load_ledger(key);
            if (!loaded) return spdlog::warn("[GuildStorage] The ledger of {} could not be read", guild->name);
            cached = ledgers_.emplace(key, std::move(*loaded)).first;
        }
        payload.rows = cached->second;
        const auto* layout = catalog_.node(it->second.node);
        for (auto& row : payload.rows) {
            row.component_index = 0;
            // The three captured rows of a material tab carry the node as AssociatedArea, the item chunk's 97 carry 0 (assumed).
            row.area = layout && row.container == layout->material_tab ? static_cast<int64_t>(row.node) : 0;
        }
    } else {
        spdlog::info("[GuildStorage] {} may not read the ledger of {}", who->name, guild->name);
    }
    try {
        sink_.send_pawn_rpc(client_key, GuildStorageCodec::kReceiveLedger, GuildStorageCodec::ledger(payload));
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The ledger of {} cannot be sent: {}", guild->name, ex.what());
    }
}

void GuildStorageService::on_close(const std::string& client_key) {
    const auto it = sessions_.find(client_key);
    if (it != sessions_.end()) it->second.open = false;
}

void GuildStorageService::refuse(const std::string& client_key, const GuildServiceEvent& event, uint8_t status, const char* why) {
    // What the client named, as the warehouse logs it: #1782's refusals ("no such item where it was said to be") said nothing of the slot or the instance.
    const auto side = [](const aoc::protocol::emit::GuildServiceContainer& c) {
        std::string out = fmt::format("location {}", c.location);
        for (const auto& ref : c.slots) out += fmt::format(" [slot {} x{} {}]", ref.slot, ref.quantity, ref.instance_id.empty() ? "-" : ref.instance_id.substr(0, 8));
        return out;
    };
    spdlog::info("[GuildStorage] {}'s storage event is refused: {}; the request: type {}, {} -> {}", client_key, why, event.type, side(event.source),
                 side(event.target));
    auto reply = event;
    reply.source.status = status;
    reply.target.status = status;
    reply.processing_state = kServiceProcessed;
    try {
        sink_.send_component_rpc(client_key, GuildRpcCodec::kClientHandleGuildStorageTransaction, GuildStorageCodec::service_event(reply));
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The refusal cannot be sent: {}", ex.what());
    }
}

void GuildStorageService::answer(const std::string& client_key, const GuildServiceEvent& event) {
    auto reply = event;
    reply.source.status = kStatusSuccess;
    reply.target.status = kStatusSuccess;
    reply.processing_state = kServiceProcessed;
    try {
        sink_.send_component_rpc(client_key, GuildRpcCodec::kClientHandleGuildStorageTransaction, GuildStorageCodec::service_event(reply));
    } catch (const std::exception& ex) {
        spdlog::warn("[GuildStorage] The answer cannot be sent: {}", ex.what());
    }
}

void GuildStorageService::on_request(const std::string& client_key, const GuildStorageRequest& request) {
    const auto& event = request.service;
    const auto no = [&](uint8_t status, const char* why) { refuse(client_key, event, status, why); };
    const auto who = sink_.character(client_key);
    const auto* guild = who ? registry_.guild_of(who->id) : nullptr;
    const auto session = sessions_.find(client_key);
    if (!who || !guild || session == sessions_.end() || !session->second.open) return no(kStatusInvalidContainer, "no guild storage is open");
    const auto* layout = catalog_.node(session->second.node);
    if (!layout) return no(kStatusInvalidContainer, "the node has no guild storage");
    // The rank is read again on every request: a rank edited (40) or reassigned (34) while the window is open takes effect at once.
    if (!rank_permits(*guild, who->id, kPermissionViewBank)) {
        session->second.open = false;
        report(client_key, GuildErrorType::NoGuildBankViewPermission);
        return no(kStatusAccessDenied, "the rank may no longer view the storage");
    }
    // The client's drop builds a Move (2) onto an empty slot or an equal stack and a Swap (4) onto another item, its right-click a Fill (3)
    // (protocol notes, the same slot widgets as the node warehouse). Add and Remove are the server's own.
    using Type = aoc::protocol::emit::ItemStorageEventCodec::EventType;
    const bool fill = event.type == static_cast<uint8_t>(Type::Fill);
    const bool swap = event.type == static_cast<uint8_t>(Type::Swap);
    if (event.type != static_cast<uint8_t>(Type::Move) && !fill && !swap)
        return no(kStatusInvalidEvent, "only a Move, a Fill or a Swap goes through a guild storage");
    // Right-click (`MakeFillEvent` protocol-ref, protocol notes:31-36) sends a Fill (3) naming
    // one or more target slots (partial stacks to top up, then empty overflow slot(s), as WarehouseService::on_storage_event
    // serves); Move and Swap remain one slot to one slot.
    if (event.source.slots.size() != 1 || event.target.slots.empty() || (!fill && event.target.slots.size() != 1))
        return no(kStatusInvalidEvent, "one slot to one slot");
    const auto& from = event.source;
    const auto& to = event.target;
    const auto& from_ref = from.slots[0];
    const auto& to_ref = to.slots[0];
    const bool from_guild = guild_side(from.location), to_guild = guild_side(to.location);
    if (!from_guild && !to_guild) return no(kStatusInvalidContainer, "neither container is the guild's");
    for (const auto* side : {&from, &to})
        if (guild_side(side->location) && side->org != guild->guid) return no(kStatusInvalidContainer, "another guild's container");
    const auto instigating = event.instigating_client.empty() ? who->id : event.instigating_client;
    // A guild side is one of the two containers; a move between them (the item chunk and the material tab) is refused.
    if (from_guild && to_guild && from.location != to.location) return no(kStatusInvalidContainer, "between the item chunk and the material tab");
    const auto& guild_container = from_guild ? from : to;
    const bool chunk = guild_container.location == kLocationGuildItemWarehouse;
    // Another city's material tab (168) is shown but not kept here: only the window's own node takes moves. The 810's FWarehouseId decides
    // when it is set; it is unset (0, 0) in every capture, and then the tab the window last selected with a 168 (or the 169) decides.
    const auto tab_node = guild_container.node ? static_cast<uint64_t>(guild_container.node) : session->second.selected;
    if (!chunk && tab_node != layout->node) return no(kStatusInvalidContainer, "another node's material tab is view-only");
    const auto guild_key = GuidHex::format(guild->guid);
    const uint64_t stored_at = chunk ? kGuildWideNode : layout->node;
    auto* held = holding(guild_key, stored_at);
    if (!held) return no(kStatusFailed, "the storage could not be read");
    // A refusal that says the client's view is not the store's (#1782: refusal after refusal until the window was opened again, which sends the
    // containers anew): the echo, then the container as it is stored, which is what that reopening did.
    const auto stale = [&](uint8_t status, const char* why) {
        no(status, why);
        send_container(client_key, *guild, *layout, guild_container.location, *held);
    };

    GuildStorageWrite write;
    write.guild = guild_key;
    write.node = stored_at;
    write.container = container_of(*layout, guild_container.location);
    write.slots = held->containers[write.container];
    const uint32_t capacity = chunk ? chunk_capacity(*layout, write.slots) : layout->tab_slots();

    // Both ends: a slot of the guild's container, or a place in the character's bags (the backpack pairs with the item chunk, a worn resource
    // bag with the material tab).
    struct End {
        bool guild = false;
        uint32_t slot = 0;
        std::optional<WarehouseLocation> at;
    };
    auto check_end = [&](End& end, bool is_target) -> bool {
        if (end.guild) {
            if (end.slot >= capacity) {
                no(kStatusInvalidSlot, "the slot is past the container");
                return false;
            }
            if (chunk && is_target && end.slot >= layout->chunk_slots && !write.slots.contains(end.slot)) {
                no(kStatusInvalidSlot, "the slot is past the container");
                return false;
            }
            return true;
        }
        const auto& side = is_target ? to : from;
        end.at = sink_.carried_location(client_key, side.location, end.slot);
        if (!end.at) {
            no(kStatusInvalidContainer, "not a container of the character's");
            return false;
        }
        using Kind = WarehouseLocation::Kind;
        if (end.at->kind != (chunk ? Kind::Backpack : Kind::ResourceBag)) {
            no(kStatusInvalidContainer, "that container is not the one this one pairs with");
            return false;
        }
        return true;
    };
    End source{from_guild, from_ref.slot, std::nullopt};
    if (!check_end(source, false)) return;
    std::vector<End> targets;
    targets.reserve(to.slots.size());
    std::set<uint32_t> named_target_slots;
    for (const auto& ref : to.slots) {
        if (!named_target_slots.insert(ref.slot).second) return no(kStatusInvalidEvent, "a target slot is named twice");
        End end{to_guild, ref.slot, std::nullopt};
        if (!check_end(end, true)) return;
        if (source.guild && end.guild && source.slot == end.slot) return no(kStatusInvalidSlot, "the item is dropped where it lies");
        targets.push_back(std::move(end));
    }
    const End& target = targets[0];
    const auto read_end = [&](const End& end) -> std::optional<aoc::items::ItemInstance> {
        if (!end.guild) return sink_.carried(client_key, *end.at);
        const auto found = write.slots.find(end.slot);
        if (found == write.slots.end()) return std::nullopt;
        return found->second;
    };
    const auto limit_of = [&](const End& end, const aoc::items::ItemVariant& variant) {
        return end.guild ? sink_.max_stack(variant) : sink_.carried_max_stack(client_key, *end.at, variant);
    };
    // What may enter the guild's container: the kind it keeps, and an item the storage can describe (GuildStorageCodec::storable).
    const auto keeps = [&](const aoc::items::ItemInstance& item) -> const char* {
        if (sink_.is_resource(item.variant) == chunk) return "the container does not take that kind of item";
        if (!GuildStorageCodec::storable(item)) return "the item cannot be kept (no creation state, or a variation)";
        return nullptr;
    };
    // The rank's rights, read on every path: an item that enters the guild's container from the bags is a deposit, one that leaves it a withdrawal.
    const auto may = [&](uint32_t permission, GuildErrorType error, const char* why) {
        if (rank_permits(*guild, who->id, permission)) return true;
        report(client_key, error);
        no(kStatusAccessDenied, why);
        return false;
    };
    const bool deposit = !source.guild, withdrawal = !target.guild;
    if ((deposit || (swap && withdrawal)) && !may(kPermissionDepositBank, GuildErrorType::NoGuildBankDepositPermission, "the rank may not deposit")) return;
    if ((withdrawal || (swap && deposit)) && !may(kPermissionWithdrawBank, GuildErrorType::NoGuildBankWithdrawPermission, "the rank may not withdraw")) return;
    // Probation and Corrupted service refusal: goods into or out of the guild's storage are refused, a move inside the container is not. After the rank's rights.
    if (deposit || withdrawal) {
        if (const auto refusal = sink_.corrupted_refusal(client_key)) {
            sink_.send_callout(client_key, *refusal);
            return no(kStatusAccessDenied, "the character is Corrupted");
        }
        if (const auto probation = sink_.probation(client_key)) {
            sink_.send_callout(client_key, *probation);
            return no(kStatusAccessDenied, "the account is on probation");
        }
    }

    const auto moving = read_end(source);
    if (!moving || moving->id != from_ref.instance_id) return stale(kStatusNoItemInSlot, "no such item where it was said to be");
    if (from_ref.quantity == 0 || from_ref.quantity > moving->quantity) return no(kStatusInvalidEvent, "more than the stack holds");
    if (const char* why = keeps(*moving)) return no(kStatusInvalidItem, why);
    if (deposit && sink_.is_personal(*moving)) return no(kStatusInvalidItem, "the item is personal and cannot be kept");
    if (withdrawal) {
        if (const auto refusal = sink_.corrupted_drop_return_refusal(client_key, *moving)) {
            sink_.send_callout(client_key, *refusal);
            return no(kStatusAccessDenied, "the item was dropped by this account while Corrupted");
        }
    }

    // The material tab is a grid (tab_columns x tab_rows) as a warehouse's tabs are (WarehouseService::plan_claim): an item anchored at slot s,
    // the cell (s % columns, s / columns), covers its footprint (FItemRecordBase.InventoryDimension) to the right and down. The client checks
    // its own view before it asks; a member's view can be a move behind another member's, and a placement taken over cells another stack
    // covers left the client and the server holding two different tabs (#1200). `leaving`: the slots whose stacks are on their way out.
    const auto footprint_of = [&](const aoc::items::ItemVariant& variant) -> aoc::items::ItemFootprint {
        if (items_) {
            try {
                return items_->at(variant.item_id).footprint;
            } catch (const std::invalid_argument&) {
            }
        }
        return {};
    };
    const auto fits_tab = [&](uint32_t slot, const aoc::items::ItemVariant& variant, std::initializer_list<uint32_t> leaving,
                              const aoc::items::ItemInstance* arrived = nullptr, uint32_t arrived_at = 0,
                              const std::vector<std::pair<uint32_t, aoc::items::ItemVariant>>* extra_arrived = nullptr) {
        if (chunk || !layout->tab_columns || !layout->tab_rows) return true;
        std::optional<aoc::items::ResourceBagLayout> grid;
        try {
            grid.emplace(aoc::items::ResourceBagDefinition{static_cast<double>(layout->tab_columns), static_cast<double>(layout->tab_rows)});
        } catch (const std::invalid_argument&) {
            return true;   // a grid the layout refuses (over 64 cells a side) keeps the slot rule
        }
        for (const auto& [at, held] : write.slots)
            if (std::find(leaving.begin(), leaving.end(), at) == leaving.end()) grid->occupy(at, footprint_of(held.variant));
        if (arrived) grid->occupy(arrived_at, footprint_of(arrived->variant));
        if (extra_arrived)
            for (const auto& [at, var] : *extra_arrived) grid->occupy(at, footprint_of(var));
        return grid->fits(slot, footprint_of(variant));
    };

    const auto row = [&](LedgerOperation op, const aoc::items::ItemInstance& item, uint32_t slot) {
        LedgerEntry entry;
        entry.player_name = who->name;
        entry.player_id = who->id;
        entry.operation = op;
        entry.node = layout->node;
        entry.container = write.container;
        entry.item = item;
        entry.slot = static_cast<int32_t>(slot);
        entry.at = sink_.now_unix();
        write.ledger.push_back(std::move(entry));
    };
    std::vector<CarriedTake> takes;
    std::vector<CarriedPut> puts;
    uint32_t moved = 0;
    if (swap) {
        // The drop on an item that cannot merge: the two exchange places whole, each keeping its instance.
        const auto other = read_end(target);
        if (!other || other->id != to_ref.instance_id) return stale(kStatusNoItemInSlot, "no such item where it was said to be");
        if (other->id == moving->id) return no(kStatusInvalidSlot, "the item is dropped where it lies");
        if (from_ref.quantity != moving->quantity) return no(kStatusInvalidEvent, "a swap moves whole stacks");
        if (const char* why = keeps(*other)) return no(kStatusInvalidItem, why);
        if (withdrawal && sink_.is_personal(*other)) return no(kStatusInvalidItem, "the item is personal and cannot be kept");
        if (deposit) {
            if (const auto refusal = sink_.corrupted_drop_return_refusal(client_key, *other)) {
                sink_.send_callout(client_key, *refusal);
                return no(kStatusAccessDenied, "the item was dropped by this account while Corrupted");
            }
        }
        if (moving->quantity > limit_of(target, moving->variant) || other->quantity > limit_of(source, other->variant))
            return no(kStatusInvalidSlot, "the stack does not fit where it was dropped");
        if (target.guild && !fits_tab(target.slot, moving->variant, {source.guild ? source.slot : target.slot, target.slot}))
            return no(kStatusInvalidSlot, "the item does not fit the tab's grid there");
        if (source.guild && !fits_tab(source.slot, other->variant, {source.slot, target.slot}, &*moving, target.slot))
            return no(kStatusInvalidSlot, "the item does not fit the tab's grid there");
        const auto put_in = [&](const End& at, const aoc::items::ItemInstance& leaving, const aoc::items::ItemInstance& arriving) {
            if (at.guild) {
                write.slots[at.slot] = arriving;
            } else {
                takes.push_back({*at.at, leaving.id, leaving.quantity});
                puts.push_back({*at.at, arriving, ""});
            }
        };
        put_in(source, *moving, *other);
        put_in(target, *other, *moving);
        if (deposit) row(LedgerOperation::Deposit, *moving, target.slot);
        if (deposit) row(LedgerOperation::Withdrawal, *other, target.slot);
        if (withdrawal) row(LedgerOperation::Deposit, *other, source.slot);
        if (withdrawal) row(LedgerOperation::Withdrawal, *moving, source.slot);
        moved = moving->quantity;
    } else {
        // A Move or a Fill: onto an empty slot up to the container's limit, or onto equal stack(s) (same rarity tier, another instance)
        // what they have room for. One target caps and the rest stays at the source; several targets (right-click Fill) must take it whole
        // (WarehouseService::on_storage_event).
        struct Placement { size_t target; uint32_t quantity; bool onto; std::string onto_id; };
        std::vector<Placement> placements;
        uint32_t remaining = from_ref.quantity;
        for (size_t i = 0; i < targets.size() && remaining; ++i) {
            const auto there = read_end(targets[i]);
            if (there && (there->id == moving->id || !aoc::items::CharacterInventory::same_stack(*there, *moving, items_)))
                return stale(kStatusInvalidSlot, "the slot is taken");
            const uint32_t limit = limit_of(targets[i], moving->variant);
            const uint32_t room = !there ? limit : there->quantity < limit ? limit - there->quantity : 0;
            const uint32_t quantity = std::min(remaining, room);
            if (!quantity) {
                if (targets.size() == 1) return stale(kStatusInvalidSlot, "the stack is full");
                continue;
            }
            placements.push_back({i, quantity, there.has_value(), there ? there->id : std::string{}});
            remaining -= quantity;
        }
        if (placements.empty()) return stale(kStatusInvalidSlot, "the stack is full");
        if (targets.size() > 1 && remaining) return no(kStatusInvalidSlot, "the stack does not fit the slots named");
        moved = from_ref.quantity - remaining;
        // Onto empty slot(s) of the tab: each footprint must lie on free cells, the source's own counting as free when it all leaves.
        std::vector<std::pair<uint32_t, aoc::items::ItemVariant>> newly_occupied;
        for (const auto& p : placements) {
            const auto& end = targets[p.target];
            if (!p.onto && end.guild) {
                if (!fits_tab(end.slot, moving->variant, {source.guild && moved == moving->quantity ? source.slot : end.slot},
                              nullptr, 0, &newly_occupied))
                    return no(kStatusInvalidSlot, "the item does not fit the tab's grid there");
                newly_occupied.emplace_back(end.slot, moving->variant);
            }
        }
        bool kept_id = false;
        for (const auto& p : placements) {
            const auto& end = targets[p.target];
            auto part = *moving;
            part.quantity = p.quantity;
            if (!p.onto) {
                if (moved == moving->quantity && !kept_id) kept_id = true;
                else part.id = sink_.new_instance_id();
            }
            if (end.guild) {
                if (p.onto) write.slots.at(end.slot).quantity += p.quantity;
                else write.slots[end.slot] = part;
            } else {
                puts.push_back({*end.at, part, p.onto_id});
            }
            if (deposit) row(LedgerOperation::Deposit, part, end.slot);
        }
        if (source.guild) {
            if (moved == moving->quantity) write.slots.erase(source.slot);
            else write.slots.at(source.slot).quantity -= moved;
        } else {
            takes.push_back({*source.at, moving->id, moved});
        }
        if (withdrawal) {
            auto taken = *moving;
            taken.quantity = moved;
            row(LedgerOperation::Withdrawal, taken, source.slot);
        }
    }

    const bool carried = deposit || withdrawal;
    switch (carried ? sink_.exchange(client_key, takes, puts, write) : sink_.store_arrangement(write)) {
        case Commit::Done: break;
        case Commit::Failed:
            return puts.empty() ? no(kStatusFailed, "the move could not be stored") : no(kStatusInvalidSlot, "the item does not fit where it was dropped");
        case Commit::Unknown:
            // It may have committed: the cached containers are the state BEFORE the move, the copy the next move would write whole containers
            // from. Forgotten (with the ledger cache): the next request of any member reads what the database holds.
            spdlog::error("[GuildStorage] {}'s move in the storage of {} ENDED IN DOUBT: the cached containers are forgotten", who->name, guild->name);
            holdings_.erase(std::make_pair(guild_key, stored_at));
            ledgers_.erase(guild_key);
            return no(kStatusFailed, "the outcome of the move is unknown");
    }
    held->containers[write.container] = write.slots;
    ++held->revision;
    if (const auto cached = ledgers_.find(guild_key); cached != ledgers_.end())
        for (const auto& entry : write.ledger) {
            cached->second.push_back(entry);
            if (cached->second.size() > kLedgerCapacity) cached->second.erase(cached->second.begin());
        }
    spdlog::info("[GuildStorage] {} {} {} ({:#x} x{}) {} slot {} to {} slot {} in {:#x}", who->name, swap ? "swaps" : "moves", moving->id.substr(0, 8),
                 moving->variant.item_id, moved, source.guild ? "guild" : "bag", source.slot, target.guild ? "guild" : "bag", target.slot, write.container);
    // The carried side's Remove first for a deposit, the guild's answer first for a withdrawal (the warehouse's order; the guild's own is not captured).
    if (deposit) sink_.send_inventory_events(client_key, instigating);
    answer(client_key, event);
    if (withdrawal && !deposit) sink_.send_inventory_events(client_key, instigating);
    // No container after the 11, not even for a split's part under a new id (#1896): a 102/104 to the mover's open window right after its own move
    // left the window dead until it was opened again (Loki 2026-12-09/10: 146 of 163 split deposits were followed by a reopening, 1 of 165 the
    // day before, when the 11 went alone). A later move that names the part by an id the store does not hold is refused and gets the container (stale).
    sync_others(client_key, *guild, *layout, write.container, *held);
}

void GuildStorageService::send_container(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout,
                                         uint8_t location, Holding& held) {
    if (location == kLocationGuildItemWarehouse) send_item_chunk(client_key, guild, layout, held);
    else send_material_tab(client_key, guild, layout, held);
}

void GuildStorageService::sync_others(const std::string& client_key, const GuildRecord& guild, const GuildStorageLayout& layout, uint64_t container,
                                      Holding& held) {
    const bool chunk = container == layout.item_chunk;
    for (auto& [key, session] : sessions_) {
        // The item chunk is the same at every node; the material tab goes to the windows at its node and to those that
        // opened it with a 168.
        const bool here = chunk || session.node == layout.node;
        const bool remote = !chunk && std::find(session.resource_nodes.begin(), session.resource_nodes.end(), layout.node) !=
                                          session.resource_nodes.end();
        if (key == client_key || !session.open || (!here && !remote)) continue;
        const auto other = sink_.character(key);
        const auto* theirs = other ? registry_.guild_of(other->id) : nullptr;
        if (!theirs || theirs->guid != guild.guid) continue;
        if (!rank_permits(*theirs, other->id, kPermissionViewBank)) {
            session.open = false;  // the rank lost the right while the window was open: no more updates, its next request is refused
            continue;
        }
        if (!chunk) {
            send_material_tab(key, guild, layout, held);
        } else if (const auto* theirs_at = catalog_.node(session.node)) {
            send_item_chunk(key, guild, *theirs_at, held);
        }
    }
}

}  // namespace aoc::guilds
