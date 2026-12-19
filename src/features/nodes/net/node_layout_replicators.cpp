// ============================================================================
//  features/nodes/net/node_layout_replicators.cpp -- see node_layout_replicators.h
//  and docs/node-layout-wire.md for the wire layout and the relevancy rule.
// ============================================================================
#include "features/nodes/net/node_layout_replicators.h"
#include "net/npc/npc_emitter.h"
#include "features/nodes/wire/node_layout_codec.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::NodeLayoutCodec;
using aoc::protocol::emit::NodeLayoutHeader;
using aoc::protocol::emit::NodeLayoutItem;
using aoc::world::CityNodeRecord;

namespace {
// Every field but the ReplicationID itself -- what `apply_items` decides a
// placement "is the same one" by (node_layout_replicators.h, "on a change,
// an item keeps its ID if every other field is equal").
bool same_placement(const NodeLayoutItem& a, const NodeLayoutItem& b) {
    return a.owner == b.owner && a.secondary == b.secondary && a.array_index == b.array_index &&
          a.asset_set == b.asset_set && a.transform == b.transform;
}
}  // namespace

NodeLayoutReplicators::NodeLayoutReplicators(const aoc::world::CityNodeCatalog& catalog,
                                            const aoc::world::NodeLayoutCatalog& layouts, INodeLayoutSink& sink)
    : layouts_(layouts), sink_(sink) {
    // One ask for all of them: while the store cannot answer, every ask is
    // a load attempt that can wait out a connect timeout.
    const std::map<int64_t, uint8_t> levels = sink_.node_levels();
    for (const auto guid : catalog.keys_on_map(kMap)) {
        const auto* record = catalog.record(guid);
        if (!record) continue;
        NodeState node;
        node.record = record;
        const auto block = sink_.allocate_block("node-layout:" + std::to_string(guid));
        node.actor = NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
        const auto stored = levels.find(guid);
        apply_items(node, stored == levels.end() ? uint8_t{0} : stored->second, sink_.plots(guid));
        nodes_.emplace(guid, std::move(node));
    }
    candidates_.reserve(nodes_.size());
    spdlog::info("[NodeLayout] {} node(s) on {}", nodes_.size(), kMap);
}

void NodeLayoutReplicators::set_riding_force_open_cm(double cm) {
    riding_force_open_cm_ = std::clamp(cm, 0.0, kNetCullDistanceCm);
}

void NodeLayoutReplicators::apply_items(NodeState& node, uint8_t level,
                                        const std::map<int64_t, world::PlotRuntimeState>& plots) {
    auto fresh = layouts_.items(*node.record, level, kNodeCulture, kNodeSeason, plots);
    std::vector<NodeLayoutItem> matched;
    matched.reserve(fresh.size());
    for (auto& item : fresh) {
        const auto old = std::find_if(node.items.begin(), node.items.end(),
                                      [&item](const NodeLayoutItem& candidate) { return same_placement(candidate, item); });
        item.replication_id = old != node.items.end() ? old->replication_id : node.next_id++;
        matched.push_back(item);
    }
    node.items = std::move(matched);
    node.level = level;
    if (node.record) sink_.layout_applied(node.record->guid, node.record->name, level, node.items);
}

void NodeLayoutReplicators::level_changed(int64_t node_guid, uint8_t new_level) {
    const auto it = nodes_.find(node_guid);
    if (it == nodes_.end()) return;
    // Nothing to rebuild: a bump alone would reopen every dormant view with
    // an empty delta, and the new PlotChangeVersion makes the client rebuild
    // the town all the same (docs/node-layout-wire.md, "Reopen").
    if (new_level == it->second.level) return;
    rebuild(node_guid, it->second, new_level);
}

void NodeLayoutReplicators::node_changed(int64_t node_guid) {
    const auto it = nodes_.find(node_guid);
    if (it == nodes_.end()) return;
    // Most plot changes place nothing new: a crate delivered or a contribution
    // counted leaves every item where it was. A bump for those made the client
    // rebuild the whole town, its IFA_NodeLayoutReplicator foliage too, with
    // every harvested plant standing again while the server held it empty
    // (#876, #960). PlotChangeVersion moves on a change to the item list only
    // (docs/node-layout-wire.md:153).
    const auto fresh =
        layouts_.items(*it->second.record, it->second.level, kNodeCulture, kNodeSeason, sink_.plots(node_guid));
    if (std::equal(fresh.begin(), fresh.end(), it->second.items.begin(), it->second.items.end(), same_placement))
        return;
    rebuild(node_guid, it->second, it->second.level);
}

std::optional<NodeLayoutReplicators::Showing> NodeLayoutReplicators::showing(int64_t node_guid) const {
    const auto it = nodes_.find(node_guid);
    if (it == nodes_.end()) return std::nullopt;
    Showing out;
    out.pieces = it->second.items.size();
    out.ever = out.pieces > 0;
    // The design default at every level (no plot state): a layout with no
    // props and no plots places nothing whatever its plots hold.
    for (uint8_t level = 0; level <= 6 && !out.ever; ++level)
        out.ever = !layouts_.items(*it->second.record, level, kNodeCulture, kNodeSeason).empty();
    return out;
}

void NodeLayoutReplicators::rebuild(int64_t node_guid, NodeState& node, uint8_t level) {
    apply_items(node, level, sink_.plots(node_guid));
    ++node.array_key;
    // Wraps 255 -> 0 (u8, never reset): harmless per OnRep_LayoutAssetSetGuids
    // (protocol notes). A fresh actor's own Current* mirror
    // defaults NodeCulture to 7, which every real NodeCulture (always 0)
    // already differs from, forcing a rebuild on the first update
    // independent of PlotChangeVersion; a reopen's mirror instead holds
    // whatever PCV was last actually received, which a changed value --
    // wrapped or not -- always differs from.
    ++node.plot_change_version;
    spdlog::info("[NodeLayout] {:#x}: level {}, {} item(s), key {}, PlotChangeVersion {}", node_guid,
                static_cast<unsigned>(level), node.items.size(), node.array_key, node.plot_change_version);
}

double NodeLayoutReplicators::distance_sq(const aoc::net::CharacterPosition& p, const NodeState& node) const {
    const auto& loc = node.record->location;
    const double dx = loc[0] - p[0], dy = loc[1] - p[1], dz = loc[2] - p[2];
    return dx * dx + dy * dy + dz * dz;
}

bool NodeLayoutReplicators::in_range(const aoc::net::CharacterPosition& p, const NodeState& node) const {
    return distance_sq(p, node) <= kNetCullDistanceCm * kNetCullDistanceCm;
}

void NodeLayoutReplicators::start_delivery(ClientState& cs, const std::string& client_key, int64_t node_guid,
                                          NodeState& node, ClientState::NodeLayoutView& view, uint32_t channel,
                                          bool is_reopen) {
    std::vector<uint32_t> deleted;
    std::vector<NodeLayoutItem> changed;
    if (is_reopen) {
        for (const auto id : view.ids)
            if (!std::any_of(node.items.begin(), node.items.end(),
                             [id](const NodeLayoutItem& item) { return item.replication_id == id; }))
                deleted.push_back(id);
        for (const auto& item : node.items)
            if (std::find(view.ids.begin(), view.ids.end(), item.replication_id) == view.ids.end())
                changed.push_back(item);
    } else {
        changed = node.items;
    }

    // Empty means no field at all (docs/node-layout-wire.md, "Empty means no
    // field") -- but only for a first open: a node with a design-empty item
    // list is never sent a record at all (retail's own Aven's End, Lionhold,
    // Samia's Hope). A reopen is never held to that: it exists exactly to
    // report a change (a level change bumped the key even where the item
    // list did not, or every item was deleted down to none), and holding it
    // back on an empty `deleted`+`changed` would leave the client's own
    // PlotChangeVersion stale.
    BunchWriter record;
    const bool has_record = is_reopen || !node.items.empty();
    if (has_record) {
        const NodeLayoutHeader header{node.level, kNodeCulture, kNodeSeason, node.plot_change_version};
        record = NodeLayoutCodec::record(header, node.array_key,
                                         is_reopen ? static_cast<int32_t>(view.array_key) : 0, deleted, changed);
    }

    NodeLayoutPlacement placement;
    placement.actor = node.actor;
    placement.node_guid = node_guid;
    placement.x_cm = node.record->location[0];
    placement.y_cm = node.record->location[1];
    placement.z_cm = node.record->location[2];
    placement.yaw_deg = node.record->rotation[1];
    placement.auth_server_id = kAuthServerId;

    const auto seq = sink_.open_sequence(cs, channel);
    view.delivery = aoc::net::PopulationDelivery{};
    view.delivery.fragments =
        NodeLayoutEmitter::build_open(placement, has_record ? &record : nullptr, /*with_exports=*/!is_reopen, channel, seq);
    // What this delivery's fragments actually encode -- node.array_key/items
    // right now, at the moment they were turned into bytes -- not whatever
    // node.array_key/items are by the time push_delivery finishes sending
    // them, which a node_changed() in between can already have moved on
    // (review finding #13).
    view.pending_array_key = node.array_key;
    view.pending_ids.clear();
    view.pending_ids.reserve(node.items.size());
    for (const auto& item : node.items) view.pending_ids.push_back(item.replication_id);
    spdlog::info("[NodeLayout] {} {:#x} -> {} on ch {}: level {}, key {}, {} deleted, {} changed, {} fragment(s)",
                 is_reopen ? "reopen" : "open", node_guid, client_key, channel, static_cast<unsigned>(node.level),
                 node.array_key, deleted.size(), changed.size(), view.delivery.fragments.size());
}

bool NodeLayoutReplicators::push_delivery(ClientState& cs, const std::string& client_key, int64_t node_guid,
                                         ClientState::NodeLayoutView& view,
                                         std::chrono::steady_clock::time_point now) {
    if (view.delivery.fragments.empty() && !view.delivery.opened) return false;
    const auto channel = sink_.acquire_channel(cs, static_cast<uint64_t>(node_guid));
    if (!channel || !sink_.deliver(cs, client_key, channel, view.delivery)) return false;
    view.close_at = now;
    // What start_delivery actually encoded, not the node's current state
    // (review finding #13) -- see NodeLayoutView::pending_array_key.
    view.array_key = view.pending_array_key;
    view.ids = std::move(view.pending_ids);
    return true;
}

bool NodeLayoutReplicators::world_load_settled(const ClientState& cs, std::chrono::steady_clock::time_point now) {
    using Teleport = aoc::net::PlayerTeleport;
    if (!cs.position_current) return false;   // still at world entry: no move yet
    // Only while the world is loading -- a teleport or login under way. A
    // player walking or riding streams levels all the time, and a
    // node coming into range then opens as it always has.
    if (!cs.teleport) return true;
    const auto stage = cs.teleport->stage();
    // A teleport's new place not taken yet: the client has not even started
    // loading it. A login's place is where the client already stands, so it
    // waits only for the quiet -- if that placing is given up (`kGiveUp`),
    // its nodes are open by then.
    if (stage == Teleport::Stage::Place && !cs.teleport->is_login()) return false;
    // Let fall (`Stage::Release`), and a login's fall guard, still wait for
    // the quiet: a hold that ran out its cap (`kLoginHoldMax`) with the
    // levels still coming in is let fall with its nodes unopened, and the
    // client is still streaming. A login's guard ends when the pawn stands,
    // at the latest at its total (`kLoginGuardTotal`); a node opens then. The
    // fall guard of a teleport that is no login's believes the player's moves
    // and lasts the whole window for one who swims or flies, so it opens as
    // a walking player's does -- discover_embersprings draws the same line.
    if (cs.teleport->finished()) return true;
    if (stage == Teleport::Stage::Guard && !cs.teleport->is_login()) return true;
    return now - cs.level_visibility_at >= Teleport::kStreamingQuiet;
}

void NodeLayoutReplicators::tick(::ClientTable& clients, int tick_ms, int opens_per_tick) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_tick_) return;
    next_tick_ = now + std::chrono::milliseconds(tick_ms);
    if (nodes_.empty()) return;

    for (auto& [client_key, cs] : clients) {
        // Where the server knows the player to be: their own newest move,
        // or before the first one, the position it restored and stood the
        // pawn at (`position_last_saved`) -- only to tell which nodes are in
        // range (`node_layouts_unopened`): no fresh open goes out before
        // `world_load_settled` (docs/node-layout-wire.md, "World load settle").
        // `position_current` itself is left alone: every other world tick
        // (the population, foliage, loot piles, gatherables, Embersprings)
        // still waits for that first move, and so does the teardown's 60 s
        // rule.
        const auto& where = cs.position_current ? cs.position_current : cs.position_last_saved;
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !where) continue;
        // Held back while this connection's ack-history window is full, as
        // every other world tick is (world_traffic_window.h): a delta reopen
        // is an update like any other, and this class has no relevancy close
        // that would have to go out regardless. A node in range without a
        // view is still counted unopened, or a teleport into range held here
        // would read its layouts as delivered.
        if (!cs.world_traffic_ready(client_key)) {
            cs.node_layouts_unopened = std::any_of(nodes_.begin(), nodes_.end(), [&](const auto& entry) {
                return !cs.node_layout_views.count(entry.first) && in_range(*where, entry.second);
            });
            continue;
        }

        // Pass 1: a dormant view a level change has gone stale under gets
        // its delta reopen; an in-flight delivery is pushed along; a
        // finished, non-dormant one gets the Dormancy close once its own
        // tick-after arrives. No relevancy close at all
        // (docs/node-layout-wire.md, "Relevancy": re-entry never reopens).
        for (auto& [guid, view] : cs.node_layout_views) {
            const auto node_it = nodes_.find(guid);
            if (node_it == nodes_.end()) continue;
            auto& node = node_it->second;
            if (view.dormant) {
                if (view.array_key == node.array_key) continue;  // nothing changed since it went dormant
                // Not while anything this channel was sent is unacknowledged:
                // with the Dormancy close lost, a reopen behind it is queued
                // by the client and freed unread once the resent close lands
                // (population_channels.h, the quarantine this never-released
                // channel does not pass through).
                const auto channel = sink_.acquire_channel(cs, static_cast<uint64_t>(guid));
                if (!channel || cs.reliable_resend.pending_on(channel)) continue;
                start_delivery(cs, client_key, guid, node, view, channel, /*is_reopen=*/true);
                view.dormant = false;
                push_delivery(cs, client_key, guid, view, now);
                continue;
            }
            if (!view.delivery.opened) {
                push_delivery(cs, client_key, guid, view, now);
                continue;
            }
            if (now < view.close_at) continue;
            const auto channel = sink_.acquire_channel(cs, static_cast<uint64_t>(guid));
            if (channel && sink_.close_dormancy(cs, client_key, channel)) {
                view.delivery = {};
                view.dormant = true;
            }
        }

        // Pass 2: a node newly in range, no view yet -- fresh open, full
        // state, exports included -- once the client's world load has
        // settled. Its open is the first of the class this connection is
        // sent, and the client loads its assets synchronously, flushing
        // every package its world streaming still has in flight in that one
        // frame: 1223-1460 of them, 72-76 s, on the two logins and the
        // teleport that timed out (docs/node-layout-wire.md, "World load settle").
        // A node left unopened, for that, a channel or the budget, is asked
        // again next tick and keeps a hold waiting (`node_layouts_unopened`).
        const bool may_open = world_load_settled(cs, now);
        const bool streaming_quiet =
            cs.level_visibility_at.time_since_epoch().count() == 0
            || now - cs.level_visibility_at >= aoc::net::PlayerTeleport::kStreamingQuiet;
        // 0 cm waits for streaming quiet even at distance 0 (negative squared floor).
        const double force_open_sq =
            riding_force_open_cm_ > 0.0 ? riding_force_open_cm_ * riding_force_open_cm_ : -1.0;
        constexpr double kNetCullSq = kNetCullDistanceCm * kNetCullDistanceCm;
        bool unopened = false;
        candidates_.clear();
        for (auto it = nodes_.begin(); it != nodes_.end(); ++it) {
            if (cs.node_layout_views.count(it->first)) continue;
            const double dist_sq = distance_sq(*where, it->second);
            if (dist_sq > kNetCullSq) continue;
            if (!may_open || (!streaming_quiet && dist_sq > force_open_sq)) {
                unopened = true;
                continue;
            }
            candidates_.emplace_back(dist_sq, it);
        }
        if (candidates_.size() > 1) {
            std::sort(candidates_.begin(), candidates_.end(), [](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first < b.first;
                return a.second->first < b.second->first;
            });
        }
        int opened = 0;
        for (const auto& [dist_sq, it] : candidates_) {
            (void)dist_sq;
            if (opened >= opens_per_tick) {
                unopened = true;
                break;
            }
            const auto guid = it->first;
            auto& node = it->second;
            const auto channel = sink_.acquire_channel(cs, static_cast<uint64_t>(guid));
            if (!channel) {
                unopened = true;
                continue;
            }
            auto& view = cs.node_layout_views[guid];
            start_delivery(cs, client_key, guid, node, view, channel, /*is_reopen=*/false);
            push_delivery(cs, client_key, guid, view, now);
            ++opened;
        }
        cs.node_layouts_unopened = unopened;
    }
}

}  // namespace aoc::net
