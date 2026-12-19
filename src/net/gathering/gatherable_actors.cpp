// Holds the bodies moved out of gatherable_actors.h.
// The header's own file comment explains the thing.
#include "net/gathering/gatherable_actors.h"
#include "util/tick_schedule.h"
#include "util/tick_workers.h"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace aoc::net {

std::vector<GatherableActors::KnownKind> GatherableActors::known_kinds() const {
    std::vector<KnownKind> out;
    for (const auto& entry : pid_catalog_.entries()) {
        const auto* def = gathering_catalog_.gatherable_actor_def(entry.gatherable_actor_def_id);
        out.push_back({entry.label, entry.gatherable_actor_def_id, def ? def->name : "?"});
    }
    return out;
}

std::optional<uint64_t> GatherableActors::resolve_name(const std::string& query) const {
    if (query.size() > 2 && query[0] == '0' && (query[1] == 'x' || query[1] == 'X')) {
        try { return std::stoull(query.substr(2), nullptr, 16); } catch (const std::exception&) { return std::nullopt; }
    }
    for (const auto& entry : pid_catalog_.entries())
        if (aoc::stats::ci_equals(entry.label, query)) return entry.gatherable_actor_def_id;
    const auto matches = gathering_catalog_.gatherable_actor_defs_by_name(query);
    if (!matches.empty()) return matches.front()->id;
    return std::nullopt;
}

GatherableActors::SpawnOutcome GatherableActors::spawn(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm,
                                                       bool no_inplace_respawn,
                                                       std::optional<std::array<double, 3>> rotation_pyr_deg) {
    return spawn_node(def_id, rarity, x_cm, y_cm, z_cm, no_inplace_respawn, /*planting=*/nullptr, /*foliage_state=*/std::nullopt,
                      rotation_pyr_deg);
}

GatherableActors::SpawnOutcome GatherableActors::spawn_planted(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm,
                                                               double z_cm, Planting planting) {
    return spawn_node(def_id, rarity, x_cm, y_cm, z_cm, /*no_inplace_respawn=*/false, &planting, /*foliage_state=*/std::nullopt);
}

GatherableActors::SpawnOutcome GatherableActors::spawn_growing(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm,
                                                               double z_cm, Planting planting, uint32_t foliage_state) {
    if (foliage_state >= kAdultFoliageState) {
        const auto error = fmt::format("a growing plant is below Adult ({}): state {} is spawn_planted's", kAdultFoliageState,
                                       foliage_state);
        spdlog::warn("[Gatherable] spawn refused: {}", error);
        return {false, 0, "", error};
    }
    return spawn_node(def_id, rarity, x_cm, y_cm, z_cm, /*no_inplace_respawn=*/false, &planting,
                      static_cast<uint8_t>(foliage_state));
}

GatherableActors::SpawnOutcome GatherableActors::spawn_node(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm,
                                                            double z_cm, bool no_inplace_respawn, const Planting* planting,
                                                            std::optional<uint8_t> foliage_state,
                                                            std::optional<std::array<double, 3>> rotation_pyr_deg) {
    const auto* def = gathering_catalog_.gatherable_actor_def(def_id);
    if (!def) {
        const auto error = fmt::format("unknown GatherableActorDef {:#x}", def_id);
        spdlog::warn("[Gatherable] spawn refused: {}", error);
        return {false, 0, "", error};
    }
    const auto* pid = pid_catalog_.find(def_id);
    if (!pid) {
        spdlog::warn("[Gatherable] spawn refused: {} ({:#x}) has no seeded PlayerInteractDefinition id",
                    def->name, def_id);
        return {false, 0, def->name, "no known PlayerInteractDefinition id for " + def->name};
    }
    const auto block =
        sink_.allocate_block("gatherable:" + std::to_string(next_index_++), no_inplace_respawn);
    if (!block.is_valid()) {
        spdlog::error("[Gatherable] spawn refused: NetGUID allocation failed for {}", def->name);
        return {false, 0, def->name, "NetGUID allocation failed"};
    }
    GatherableNode node;
    node.def_id = def_id;
    node.rarity = rarity;
    node.no_inplace_respawn = no_inplace_respawn;
    node.x_cm = x_cm; node.y_cm = y_cm; node.z_cm = z_cm;
    if (planting) {
        node.planted = true;
        node.harvest_owner = planting->harvest_owner;
        node.yaw_deg = planting->yaw_deg;
    }
    if (rotation_pyr_deg) {
        node.pitch_deg = (*rotation_pyr_deg)[0];
        node.yaw_deg = (*rotation_pyr_deg)[1];
        node.roll_deg = (*rotation_pyr_deg)[2];
    }
    node.foliage_state = foliage_state;
    node.actor = aoc::net::NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
    // GatherableGuid A-D: minted like the loot pile's own GUID rule --
    // one random_item_instance_id() string, parsed into the four u32
    // words (loot_piles.inl's own register_loot_pile).
    if (const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(sink_.random_instance_id()))
        node.gatherable_guid = *guid;
    node.interaction_def_id = *pid;
    const auto actor_id = node.actor.ObjectId;
    spdlog::info("[Gatherable] {} ({:#x}) spawned at ({:.0f},{:.0f},{:.0f}) rarity {}, actor {:#x}{}",
                def->name, def_id, x_cm, y_cm, z_cm, static_cast<unsigned>(rarity), actor_id,
                rotation_pyr_deg ? fmt::format(", leaning with the ground (pitch {:.1f}, roll {:.1f})",
                                               (*rotation_pyr_deg)[0], (*rotation_pyr_deg)[2])
                                 : std::string());
    if (planting)
        spdlog::info("[Gatherable] node {:#x} is a planted plant, harvested by {}, {}", actor_id,
                    planting->harvest_owner.empty() ? "anyone" : planting->harvest_owner,
                    foliage_state ? fmt::format("growing at state {}", static_cast<unsigned>(*foliage_state))
                                  : std::string("full-grown"));
    if (const auto [it, added] = nodes_.emplace(actor_id, std::move(node)); added)
        cells_[cell_of(it->second.x_cm, it->second.y_cm)].push_back({actor_id, it->second.x_cm, it->second.y_cm});
    return {true, actor_id, def->name, ""};
}

uint64_t GatherableActors::cell_of(double x_cm, double y_cm) const {
    const double side = std::max(visibility_radius_cm_, 1.0);
    const auto cx = static_cast<int32_t>(std::floor(x_cm / side));
    const auto cy = static_cast<int32_t>(std::floor(y_cm / side));
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

void GatherableActors::nodes_near(const aoc::net::CharacterPosition& p, std::vector<Nearby>& out) const {
    out.clear();
    const double side = std::max(visibility_radius_cm_, 1.0);
    const double reach = visibility_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    const double reach2 = reach * reach;
    // The squares the close radius touches: three or four each way at the 1.25 close scale. Floored off the radius in
    // world space, which can round a square's worth only for a node a rounding error from 1.25x -- a quarter of the
    // visibility radius past anything this opens.
    const auto x0 = static_cast<int32_t>(std::floor((p[0] - reach) / side)), x1 = static_cast<int32_t>(std::floor((p[0] + reach) / side));
    const auto y0 = static_cast<int32_t>(std::floor((p[1] - reach) / side)), y1 = static_cast<int32_t>(std::floor((p[1] + reach) / side));
    for (int32_t cx = x0; cx <= x1; ++cx)
        for (int32_t cy = y0; cy <= y1; ++cy) {
            const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
            const auto it = cells_.find(key);
            if (it == cells_.end()) continue;
            for (const auto& entry : it->second) {
                const double ex = entry.x_cm - p[0], ey = entry.y_cm - p[1];
                if (const double distance2 = ex * ex + ey * ey; distance2 <= reach2) out.emplace_back(entry.id, distance2);
            }
        }
    std::sort(out.begin(), out.end());
}

void GatherableActors::set_workers(aoc::util::TickWorkers* workers) {
    workers_ = workers;
    near_.assign(workers ? workers->workers() : 1, {});
}

bool GatherableActors::try_interact(ClientState& cs, const std::string& client_key, uint64_t ic_object_id) {
    auto* node = find_by_interactable(ic_object_id);
    if (!node) return false;
    const uint64_t actor_id = node->actor.ObjectId;
    // A plant still growing is the native placeable actor: a real client was
    // offered nothing to press on it at any state (docs/freeholds.md:851-854),
    // and the plant is chopped at Adult only ("Full-grown only", the user,
    // 2026-10-15) -- when the planting component has swapped it for a choppable
    // node. A press that reaches here anyway is ours, and ignored.
    if (node->foliage_state) {
        spdlog::info("[Gatherable] {} interacted with growing plant {:#x} (state {}) -- ignored", client_key, actor_id,
                    static_cast<unsigned>(*node->foliage_state));
        return true;
    }
    if (node->gathered) {
        spdlog::info("[Gatherable] {} interacted with gathered node {:#x} -- ignored", client_key, actor_id);
        return true;
    }
    if (!node->harvester.empty() && node->harvester != client_key) {
        spdlog::info("[Gatherable] {} interacted with node {:#x} but {} is already harvesting it -- ignored",
                    client_key, actor_id, node->harvester);
        return true;
    }
    if (!cs.position_current ||
        std::hypot(node->x_cm - (*cs.position_current)[0], node->y_cm - (*cs.position_current)[1]) > interact_reach_cm_) {
        spdlog::info("[Gatherable] {} interacted with node {:#x} out of range -- ignored", client_key, actor_id);
        return true;
    }
    const auto* def = gathering_catalog_.gatherable_actor_def(node->def_id);
    const auto* interaction =
        def && def->interaction_id ? gathering_catalog_.interaction(def->interaction_id) : nullptr;
    if (!interaction) {
        spdlog::warn("[Gatherable] node {:#x}: def {:#x} names no resolvable interaction -- ignored",
                    actor_id, node->def_id);
        return true;
    }
    const auto character = sink_.character(client_key);
    if (!character) return true;
    // A planted plant is harvested by its owner alone: before the tool check,
    // so nobody else is told about their tool, and before anything is
    // committed to `cs.gathering` (the user was not asked; the plan's default,
    // docs/freeholds.md "Planting", decision 5). A node without an owner -- every
    // world node -- lets everyone through, as it always did.
    if (!node->harvest_owner.empty() && node->harvest_owner != character->identity.id) {
        spdlog::info("[Gatherable] {} interacted with plant {:#x} of {} -- ignored, only its owner harvests it",
                    character->identity.name, actor_id, node->harvest_owner);
        return true;
    }
    const auto inventory = sink_.inventory(character->identity.id);
    if (!inventory) return true;
    auto result = aoc::world::Gathering::start_interaction(*interaction, inventory->equipment, sink_.now_seconds(),
                                                            sink_.item_definitions());
    if (!result.started) {
        if (result.reason == aoc::world::GatheringRejectReason::WrongToolEquipped)
            spdlog::info("[Gatherable] {} has no tool equipped for {}", character->identity.name, def->name);
        else if (result.reason == aoc::world::GatheringRejectReason::BrokenTool)
            sink_.broken_tool(cs, client_key, *character, *inventory,
                              static_cast<aoc::items::EquipSlot>(interaction->tool_type), def->name);
        else
            spdlog::warn("[Gatherable] {}: an unmodelled tool slot for {} -- ignored", character->identity.name,
                        def->name);
        return true;
    }
    // grant_gathering_reward's own "subject" for its log lines --
    // GatheringNode::foliage_name is read generically there whenever
    // carcass_actor is unset, which is exactly this session's own case
    // (docs/gathering-wire.md "Loot roll").
    result.session.node.foliage_name = def->name;
    // A planted plant's harvest is raised to its rarity's floor whatever the
    // tuning switch says (GatheringTuning::raise_quality); `start_session` below
    // sets the node's actor and rarity in the same session and leaves this alone.
    result.session.node.gatherable_planted = node->planted;
    if (!sink_.start_session(cs, client_key, std::move(result.session), *character, def->name, actor_id,
                             node->rarity))
        return true;  // the certification gate already logged its own line

    auto& view = cs.gatherable_views[actor_id];
    const auto channel = sink_.acquire_channel(cs, actor_id);
    if (channel) {
        // Dormant, or never opened at all yet (open_fragments always
        // sets bOpen, so the same reopen call covers a genuine first
        // sight too): the reopen. Still open (a fresh delivery finished,
        // or is mid-flight): a close followed by a reopen on the same
        // channel is unsafe -- population_channels.h:42-63, a lost close
        // frees the client's own queued reopen -- so send just the IC's
        // h3/h9 wake delta instead, a plain reliable update, no close at
        // all (docs/gathering-wire.md "78 -> try_interact").
        if (view.dormant || !(view.delivery.opened || !view.delivery.fragments.empty())) {
            send_wakeup_reopen(cs, client_key, channel, *node, cs.char_id, view);
            view.dormant = false;
        } else {
            send_wake_update(cs, client_key, channel, *node, cs.char_id);
        }
    } else {
        spdlog::warn("[Gatherable] node {:#x}: no channel for the wake-up reopen to {}", actor_id, client_key);
    }
    node->harvester = client_key;
    held_.insert(actor_id);
    view.harvesting = true;
    view.abandon_after_open = false;
    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
    if (!sink_.channeling_start(cs, client_key, node->actor))
        spdlog::warn("[Gatherable] ChannelingData start could not be sent to {}", client_key);
    const double duration_s = cs.gathering ? cs.gathering->node.duration_s : 0.0;
    spdlog::info("[Gatherable] {} starts harvesting {} (node {:#x}), due in {:.1f}s", character->identity.name,
                def->name, actor_id, duration_s);
    return true;
}

void GatherableActors::finish(::ClientTable& clients, ClientState& cs, const std::string& client_key,
                              const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node) {
    const uint64_t actor_id = node.gatherable_actor;
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) {
        spdlog::warn("[Gatherable] {} finished harvesting node {:#x} but it no longer exists -- no loot, ending cast "
                     "bar with FINISH_FAIL",
                     client_key, actor_id);
        abandon(cs, client_key, actor_id);
        return;
    }
    auto& gn = it->second;

    // 1. the loot. A grant that throws pays nothing, so the node is not gathered: the harvest ends as an interrupt
    // ends it (`abandon`: FINISH_FAIL, the lock let go, the view closed), and the same player can start it again.
    // Without this the throw left through the tick's catch with the bar open and the node held by this harvester.
    const aoc::net::CharacterPosition pile_position{gn.x_cm, gn.y_cm, gn.z_cm};
    try {
        sink_.grant_reward(cs, client_key, state, node, pile_position);
    } catch (const std::exception& ex) {
        spdlog::error("[Gatherable] the harvest of node {:#x} by {} could not be paid: {} -- FINISH_FAIL sent, the "
                      "node is free again", actor_id, state.identity.name, ex.what());
        abandon(cs, client_key, actor_id);
        return;
    }

    // 2. gathered_update to every viewer (broadcast_gathered).
    broadcast_gathered(clients, client_key, actor_id, gn);

    // 3. ChannelingData finish.
    sink_.channeling_finish(cs, client_key, gn.actor,
                            aoc::protocol::emit::InteractableChannelCodec::kChannelingFinishSuccess);

    // 4. a Dormancy close on the next tick: stop holding the
    // harvester's own channel open, nothing more to send here.
    auto& harvested_view = cs.gatherable_views[actor_id];
    harvested_view.harvesting = false;
    cs.active_gatherable_views.sync(actor_id, harvested_view.dormant, harvested_view.shown_gathered);
    gn.harvester.clear();

    // 5. a despawn deferred while this was being harvested (item 1)
    // completes now: the loot and ChannelingData finish above already
    // went out normally, and there is no node left to respawn, so this
    // closes every view (this one included, no longer harvesting) and
    // erases the node instead of scheduling anything. Otherwise:
    // gathered, and the respawn clock -- unless this is a spawner node
    // (item 3), which is never respawned in place: it goes on
    // `take_harvested` instead, for the driver to remove and spawn its
    // replacement elsewhere.
    after_gathered(actor_id, gn, clients);
    spdlog::info("[Gatherable] {} finishes harvesting node {:#x}", state.identity.name, actor_id);
}

void GatherableActors::broadcast_gathered(::ClientTable& clients, const std::string& client_key, uint64_t actor_id,
                                          GatherableNode& gn) {
    // gathered_update (h27=1 + the IC lock) to every connection that
    // currently has a view of this node, not the harvester alone (item
    // 3): the lock names the harvester regardless of who is watching, so
    // the same delta goes out to every viewer, reopening first if a view
    // went dormant -- the harvester's own view should not have,
    // `harvesting` keeps the tick from closing it, but this stays
    // defensive the way loot_piles.inl's own interact handler still
    // checks `view.dormant` even though a similar guard exists there
    // too. Each viewer notified gets `shown_gathered` set and is left
    // for the ordinary tick to close to Dormancy again, the same as the
    // harvester's own view always was.
    //
    // With no harvester at all (`mark_gathered` with an empty key: the dev
    // API's res.deplete, nobody logged in to harvest as) each viewer's lock
    // names that viewer's own pawn -- what a GM's own `!res harvested` has
    // always shown that GM -- and with nobody watching nothing is sent.
    const auto delta_for = [this, &gn](const std::string& key) {
        const auto player_block = sink_.allocate_block(key);
        const aoc::protocol::emit::FIntrepidNetworkGUID interacting_pawn{
            player_block.pawn, 60u, aoc::protocol::randomizer_for(player_block.pawn)};
        aoc::protocol::emit::BunchWriter delta;
        aoc::protocol::emit::GatherableActorCodec::gathered_update(
            gn.actor, interacting_pawn, aoc::protocol::emit::InteractableChannelCodec::kHuntingIcLockStatus, delta);
        return delta;
    };
    std::optional<aoc::protocol::emit::BunchWriter> shared;
    if (!client_key.empty()) shared = delta_for(client_key);
    for (auto& [viewer_key, viewer_cs] : clients) {
        if (viewer_cs.phase < ClientState::CONNECTED) continue;
        const auto view_it = viewer_cs.gatherable_views.find(actor_id);
        if (view_it == viewer_cs.gatherable_views.end()) continue;
        const auto delta = shared ? *shared : delta_for(viewer_key);
        auto& view = view_it->second;
        const auto channel = sink_.acquire_channel(viewer_cs, actor_id);
        if (!channel) {
            spdlog::warn("[Gatherable] node {:#x}: no channel for the gathered update to {}", actor_id,
                        viewer_key);
            continue;
        }
        if (view.dormant) {
            send_idle_reopen(viewer_cs, viewer_key, channel, gn, view);
            view.dormant = false;
        }
        if (sink_.send_reliable(viewer_cs, viewer_key, channel, delta)) view.shown_gathered = true;
        viewer_cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
    }
}

void GatherableActors::after_gathered(uint64_t actor_id, GatherableNode& gn, ::ClientTable& clients) {
    gn.gathered = true;
    const auto* def = gathering_catalog_.gatherable_actor_def(gn.def_id);
    if (gn.despawn_pending) {
        complete_despawn(actor_id, clients);
    } else if (gn.planted) {
        // "Gone, slot freed" (docs/freeholds.md "Planting", the user,
        // 2026-10-15): a harvested plant is not respawned, whatever its def's
        // own timing says. It stays gathered until the planting component sees
        // that (`node()`) and removes it, so a plant whose row could not be
        // deleted yet does not come back in the meantime.
        gn.respawns = false;
        spdlog::info("[Gatherable] node {:#x} ({}) is a planted plant -- harvested, no respawn", actor_id,
                    def ? def->name : "?");
    } else if (gn.no_inplace_respawn) {
        gn.respawns = false;
        harvested_spawner_actor_ids_.push_back(actor_id);
        spdlog::debug("[Gatherable] node {:#x} ({}) is a spawner node -- queued for take_harvested, no "
                     "in-place respawn",
                     actor_id, def ? def->name : "?");
    } else {
        // One harvest-timing rule for every node (item 5): the same
        // empty_duration/override_respawn_duration -> HarvestTiming
        // formula the spawner's own `replace` timer uses
        // (world/gathering/gatherable_spawner.h), not this class's own
        // separate rule any more. This changes a GM-spawned ore from
        // "never respawns" (override_respawn_duration 0) to "respawns
        // after its empty_duration" -- intended: one rule for every
        // node, not two.
        const double respawn_seconds =
            aoc::world::harvest_timing(aoc::world::gatherable_def_timing(gathering_catalog_, gn.def_id),
                                       respawn_override_seconds_)
                .replacement_delay_s;
        if (respawn_seconds > 0) {
            gn.respawns = true;
            gn.respawn_at = std::chrono::steady_clock::now() +
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(respawn_seconds));
            respawn_clocks_.emplace(gn.respawn_at, actor_id);
        } else {
            gn.respawns = false;
            spdlog::info("[Gatherable] node {:#x} ({}) has no respawn duration -- staying gathered", actor_id,
                        def ? def->name : "?");
        }
    }
}

bool GatherableActors::mark_gathered(uint64_t actor_id, ::ClientTable& clients, const std::string& by_client_key,
                                     std::string& refusal) {
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) { refusal = "no such node"; return false; }
    auto& gn = it->second;
    if (gn.foliage_state) { refusal = "a plant that is still growing has nothing to harvest"; return false; }
    if (gn.gathered) { refusal = "already harvested"; return false; }
    if (!gn.harvester.empty()) { refusal = "someone is harvesting it"; return false; }
    broadcast_gathered(clients, by_client_key, actor_id, gn);
    after_gathered(actor_id, gn, clients);
    spdlog::info("[Gatherable] node {:#x} marked harvested by a GM ({})", actor_id,
                 by_client_key.empty() ? "nobody behind it: the dev API's res.deplete" : by_client_key);
    return true;
}

bool GatherableActors::respawn_now(uint64_t actor_id, std::string& refusal) {
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) { refusal = "no such node"; return false; }
    auto& gn = it->second;
    if (!gn.gathered) { refusal = "already full"; return false; }
    if (gn.no_inplace_respawn) { refusal = "a rare spawner node: respawn it by its r<id>"; return false; }
    if (gn.planted) { refusal = "a planted plant is gone once harvested, it does not respawn"; return false; }
    // Due now: the tick's own respawn_due sends the un-gather to its viewers
    // the same way an ordinary respawn does.
    gn.respawns = true;
    gn.respawn_at = std::chrono::steady_clock::now();
    respawn_clocks_.emplace(gn.respawn_at, actor_id);
    next_tick_ = {};
    return true;
}

bool GatherableActors::grow(uint64_t actor_id, uint32_t foliage_state, ::ClientTable& clients, std::string& refusal) {
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) { refusal = "no such node"; return false; }
    auto& gn = it->second;
    if (!gn.foliage_state) { refusal = "not a plant that is still growing"; return false; }
    if (foliage_state >= kAdultFoliageState) {
        refusal = "a full-grown plant is swapped for a choppable node (spawn_planted), not grown";
        return false;
    }
    if (static_cast<uint32_t>(*gn.foliage_state) == foliage_state) return true;  // nothing changed, nothing to send
    gn.foliage_state = static_cast<uint8_t>(foliage_state);

    // The state to every connection that has a view of the node (the shape of
    // `broadcast_gathered`): an open view gets the h29 delta alone, a dormant
    // one is reopened -- `send_idle_reopen` builds the open from the node, so
    // it carries the new state -- and the tick lets it go dormant again. A view
    // still mid-delivery is skipped: its open was built at the old state, and
    // showing it until the connection's next reopen is the one limit (header).
    aoc::protocol::emit::BunchWriter delta;
    aoc::protocol::emit::GatherableActorCodec::foliage_update(*gn.foliage_state, delta);
    for (auto& [viewer_key, viewer_cs] : clients) {
        if (viewer_cs.phase < ClientState::CONNECTED) continue;
        const auto view_it = viewer_cs.gatherable_views.find(actor_id);
        if (view_it == viewer_cs.gatherable_views.end()) continue;
        auto& view = view_it->second;
        if (!view.dormant && !view.delivery.opened) {
            spdlog::info("[Gatherable] node {:#x}: {} is still receiving its open -- the new state waits for its next reopen",
                        actor_id, viewer_key);
            continue;
        }
        const auto channel = sink_.acquire_channel(viewer_cs, actor_id);
        if (!channel) {
            spdlog::warn("[Gatherable] node {:#x}: no channel for the new state to {}", actor_id, viewer_key);
            continue;
        }
        if (view.dormant) {
            send_idle_reopen(viewer_cs, viewer_key, channel, gn, view);
            view.dormant = false;
            viewer_cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
        } else if (!sink_.send_reliable(viewer_cs, viewer_key, channel, delta)) {
            spdlog::warn("[Gatherable] node {:#x}: the new state could not be sent to {}", actor_id, viewer_key);
        }
    }
    spdlog::info("[Gatherable] growing plant {:#x} is now at state {}", actor_id, foliage_state);
    return true;
}

std::vector<GatherableActors::NodeInfo> GatherableActors::nodes() const {
    std::vector<NodeInfo> out;
    out.reserve(nodes_.size());
    for (const auto& [actor_id, gn] : nodes_) out.push_back(info_of(actor_id, gn));
    return out;
}

std::optional<GatherableActors::NodeInfo> GatherableActors::node(uint64_t actor_id) const {
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) return std::nullopt;
    return info_of(actor_id, it->second);
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GatherableActors::actor_guid(uint64_t actor_id) const {
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) return std::nullopt;
    return it->second.actor;
}

GatherableActors::NodeInfo GatherableActors::info_of(uint64_t actor_id, const GatherableNode& gn) const {
    const auto* def = gathering_catalog_.gatherable_actor_def(gn.def_id);
    NodeInfo info{actor_id, gn.def_id, def ? def->name : "?", gn.rarity, gn.x_cm, gn.y_cm, gn.z_cm, gn.gathered,
                  gn.no_inplace_respawn};
    if (gn.gathered && gn.respawns)
        info.respawn_in_seconds = std::chrono::duration<double>(gn.respawn_at - std::chrono::steady_clock::now()).count();
    info.planted = gn.planted;
    info.harvest_owner = gn.harvest_owner;
    info.foliage_state = gn.foliage_state;
    return info;
}

void GatherableActors::abandon(ClientState& cs, const std::string& client_key, uint64_t actor_id) {
    constexpr auto kFail = aoc::protocol::emit::InteractableChannelCodec::kChannelingFinishFail;
    const auto it = nodes_.find(actor_id);
    if (it == nodes_.end()) {
        // A despawn waits for a harvester (`node_busy`), so this is not
        // expected; the cast bar still has to end, and any view still left on
        // the connection must not stay marked `harvesting`.
        sink_.channeling_finish(cs, client_key, {}, kFail);
        cs.gatherable_views.erase(actor_id);
        cs.active_gatherable_views.erase(actor_id);
        return;
    }
    auto& node = it->second;
    sink_.channeling_finish(cs, client_key, node.actor, kFail);
    if (node.harvester == client_key) node.harvester.clear();
    const auto view = cs.gatherable_views.find(actor_id);
    if (view == cs.gatherable_views.end()) return;
    view->second.harvesting = false;
    // Close the view so Pass 2 reopens the node cleanly in its idle shape:
    // the in-place 0x18000000 IC delta left the client's IC stuck after a mob
    // interrupted a harvest, making the node un-gatherable. If a wake-up reopen
    // is still mid-delivery, mark `abandon_after_open` so Pass 1 closes it once
    // the open finishes.
    if (!view->second.dormant && !view->second.delivery.opened && !view->second.delivery.fragments.empty()) {
        view->second.abandon_after_open = true;
        return;
    }
    if (view->second.dormant || view->second.delivery.opened) {
        close_view(cs, client_key, actor_id, node, view->second);
        cs.gatherable_views.erase(view);
        cs.active_gatherable_views.erase(actor_id);
    }
}

std::vector<uint64_t> GatherableActors::take_harvested() {
    auto out = std::move(harvested_spawner_actor_ids_);
    harvested_spawner_actor_ids_.clear();
    return out;
}

void GatherableActors::despawn(uint64_t actor_id, ::ClientTable& clients) {
    const auto node_it = nodes_.find(actor_id);
    if (node_it == nodes_.end()) return;
    if (node_busy(actor_id, node_it->second, clients)) {
        node_it->second.despawn_pending = true;
        held_.insert(actor_id);
        spdlog::info("[Gatherable] node {:#x} despawn deferred -- still harvesting or mid-delivery", actor_id);
        return;
    }
    complete_despawn(actor_id, clients);
}

void GatherableActors::tick(::ClientTable& clients, int tick_ms, int opens_per_tick) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_tick_) return;
    next_tick_ = util::next_on_phase(now, std::chrono::milliseconds(tick_ms), util::kGatherablesPhase);

    respawn_due(clients);
    if (nodes_.empty()) return;
    release_abandoned_harvests(clients);

    if (near_.empty()) near_.assign(1, {});
    if (!workers_) {
        for (auto& [client_key, cs] : clients) {
            if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
            serve(cs, client_key, now, opens_per_tick, near_[0]);
        }
        return;
    }
    // On the pool: each connection's passes touch that connection alone (its views, its channels, its sends, which an
    // open TickBatchScope collects in its own batch) and read nodes_ and cells_, which nothing changes until `tick`
    // returns. The caller holds client_mu_ throughout; nothing a job calls may take it.
    std::vector<std::pair<ClientState*, const std::string*>> serving;
    serving.reserve(clients.size());
    for (auto& [client_key, cs] : clients)
        if (cs.phase >= ClientState::CONNECTED && cs.world_bootstrap_complete && cs.position_current)
            serving.emplace_back(&cs, &client_key);
    workers_->run(serving.size(), [&](size_t i, size_t worker) {
        serve(*serving[i].first, *serving[i].second, now, opens_per_tick, near_[worker]);
    });
}

void GatherableActors::serve(ClientState& cs, const std::string& client_key, std::chrono::steady_clock::time_point now,
                             int opens_per_tick, std::vector<Nearby>& nearby) {
    {
        // Channels this connection has let go (Pass 0 below, or a
        // `despawn`) whose close the client has since acknowledged:
        // reclaimed here every tick regardless of what else runs this
        // tick, since the monster/world-object ticks return at once
        // with nothing loaded and would otherwise never reclaim a
        // gatherable-released channel on a server running gatherable
        // nodes alone (GameServer::reclaim_channels).
        sink_.reclaim_channels(cs);

        // Pass 0: relevancy close. A view whose player has walked past
        // 1.25x the visibility radius (MonsterPopulation::
        // kCloseRadiusScale -- the same wider-than-open close radius
        // monster_population.inl/world_objects.inl already use, so a
        // player standing right on the open boundary does not open and
        // close the same actor every tick) is closed and its channel
        // released -- until now nothing ever gave a gatherable channel
        // back at all (the file's own header). Never while harvesting:
        // the interaction's own lock must not lose its channel out from
        // under it. Never mid-delivery either: an unopened, non-dormant
        // view is left for Pass 1 below to finish, the same rule the
        // population's own close loop follows for a partial open.
        //
        // The views and `nearby` both ascend by id, so one walk down both tells which views are still in the close
        // radius: a dormant view of a node nobody touches costs a step of that walk a tick, no lookup.
        nodes_near(*cs.position_current, nearby);
        auto close = nearby.begin();
        for (auto it = cs.gatherable_views.begin(); it != cs.gatherable_views.end();) {
            auto& view = it->second;
            while (close != nearby.end() && close->first < it->first) ++close;
            const bool within = close != nearby.end() && close->first == it->first;
            if (within || view.harvesting || (!view.dormant && !view.delivery.opened)) { ++it; continue; }
            const auto node_it = nodes_.find(it->first);
            if (node_it == nodes_.end()) { ++it; continue; }
            close_view(cs, client_key, it->first, node_it->second, view);
            cs.active_gatherable_views.erase(it->first);
            it = cs.gatherable_views.erase(it);
        }

        // Held back while this connection's ack-history window is full
        // (world_traffic_window.h): Pass 0 above still ran, since a
        // relevancy close is not one of the sends this holds -- only
        // Passes 1, 1b and 2 (opens, deliveries, updates) wait. Resumes
        // next tick once the client catches up on its acks.
        if (!cs.world_traffic_ready(client_key)) return;

        // Pass 1: a delivery still in flight, or a Dormancy close now owed.
        // Scoped via `active_gatherable_views.non_dormant()` so steady-state
        // dormant views are skipped in O(1).
        if (cs.active_gatherable_views.has_non_dormant()) {
            std::vector<uint64_t> non_dormant(cs.active_gatherable_views.non_dormant().begin(),
                                              cs.active_gatherable_views.non_dormant().end());
            std::sort(non_dormant.begin(), non_dormant.end());
            for (const uint64_t actor_id : non_dormant) {
                const auto it = cs.gatherable_views.find(actor_id);
                if (it == cs.gatherable_views.end()) {
                    cs.active_gatherable_views.erase(actor_id);
                    continue;
                }
                auto& view = it->second;
                if (view.dormant) {
                    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
                    continue;
                }
                if (!view.delivery.opened) {
                    if (view.delivery.fragments.empty()) continue;  // nothing started, nothing to push
                    const auto channel = sink_.acquire_channel(cs, actor_id);
                    if (channel && sink_.deliver(cs, client_key, channel, view.delivery)) {
                        if (view.abandon_after_open) {
                            view.abandon_after_open = false;
                            if (const auto node_it = nodes_.find(actor_id); node_it != nodes_.end())
                                close_view(cs, client_key, actor_id, node_it->second, view);
                            cs.gatherable_views.erase(it);
                            cs.active_gatherable_views.erase(actor_id);
                            continue;
                        }
                        view.close_at = now;
                    }
                    continue;
                }
                if (view.harvesting || now < view.close_at) continue;
                const auto channel = sink_.acquire_channel(cs, actor_id);
                if (channel && sink_.close_dormancy(cs, client_key, channel)) {
                    view.delivery = {};
                    view.dormant = true;
                    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
                }
            }
        }

        // Pass 1b: a view shown gathered whose node has since respawned
        // while this connection was out of range -- respawn_due above
        // left the view alone rather than erase it (item 4,
        // docs/gathering-wire.md "Actor-Pfad (GatherableActor), stage
        // 1"), so it catches up here now that this connection is back in
        // range: the same reopen-if-dormant + respawn_update send
        // respawn_due itself gives an in-range viewer at the moment the
        // node respawns. Scoped via `active_gatherable_views.shown_gathered()`.
        if (cs.active_gatherable_views.has_shown_gathered()) {
            std::vector<uint64_t> gathered_views(cs.active_gatherable_views.shown_gathered().begin(),
                                                 cs.active_gatherable_views.shown_gathered().end());
            std::sort(gathered_views.begin(), gathered_views.end());
            for (const uint64_t actor_id : gathered_views) {
                const auto it = cs.gatherable_views.find(actor_id);
                if (it == cs.gatherable_views.end()) {
                    cs.active_gatherable_views.erase(actor_id);
                    continue;
                }
                auto& view = it->second;
                if (!view.shown_gathered) {
                    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
                    continue;
                }
                const auto node_it = nodes_.find(actor_id);
                if (node_it == nodes_.end() || node_it->second.gathered) continue;
                if (!in_range(*cs.position_current, node_it->second)) continue;
                const auto channel = sink_.acquire_channel(cs, actor_id);
                if (!channel) continue;
                if (send_respawn_update(cs, client_key, channel, node_it->second, view)) {
                    view.close_at = now;
                    view.shown_gathered = false;
                    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
                } else {
                    cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
                }
            }
        }

        // Pass 2: a node newly in range, not gathered, no view yet --
        // fresh open with exports. explicit_not_gathered=true: an opt-in,
        // harmless explicit h27=0 (item 4) -- every connection that has
        // ever seen this actor gathered keeps its view rather than
        // reaching this pass at all (Pass 1b above, respawn_due), so
        // this is defensive rather than presently load-bearing.
        // despawn_pending also skips: a new viewer must not start
        // watching a node a `despawn` already has queued to go away
        // (item 1) -- despawn/finish/release_abandoned_harvests are the
        // only ones that ever add or complete a view for it from here.
        int opened = 0;
        const double open2 = visibility_radius_cm_ * visibility_radius_cm_;
        for (const auto& [actor_id, distance2] : nearby) {
            if (distance2 > open2 || cs.gatherable_views.count(actor_id)) continue;
            auto& node = nodes_.at(actor_id);
            if (node.gathered || node.despawn_pending) continue;
            const auto channel = sink_.acquire_channel(cs, actor_id);
            if (!channel) continue;
            auto& view = cs.gatherable_views[actor_id];
            const auto fields = fields_for(node);
            aoc::protocol::emit::BunchWriter payload;
            size_t split = 0;
            aoc::protocol::emit::GatherableActorCodec::open_payload(fields, payload, &split, /*with_exports=*/true,
                                                                     /*with_archetype=*/true,
                                                                     /*explicit_not_gathered=*/true);
            const auto seq = first_open_sequence(cs, channel);
            view.delivery.fragments = aoc::net::NpcEmitter::open_fragments(payload, split, channel, seq);
            if (sink_.deliver(cs, client_key, channel, view.delivery)) view.close_at = now;
            cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
            if (++opened >= opens_per_tick) break;
        }
    }
}

GatherableActors::GatherableNode* GatherableActors::find_by_interactable(uint64_t ic_object_id) {
    // The IC is actor+2 (field 78's own target): one lookup, not a walk of every node per press.
    const auto it = nodes_.find(ic_object_id - 2);
    return it == nodes_.end() ? nullptr : &it->second;
}

aoc::protocol::emit::GatherableActorFields GatherableActors::fields_for(const GatherableNode& node) const {
    aoc::protocol::emit::GatherableActorFields f;
    f.actor = node.actor;
    f.x_cm = node.x_cm; f.y_cm = node.y_cm; f.z_cm = node.z_cm;
    // No per-def movement data is read anywhere (h7 is a species
    // property docs/gathering-wire.md notes only two of six known kinds
    // even carry it) -- absent rather than guessed at. The rotation is
    // pitch/yaw/roll: a planted plant has a yaw (the turn it was planted at)
    // and a spawner's rare on a rock its lean with the ground (`spawn`'s
    // rotation); every other world node's is 0.
    f.rotation_pyr_deg = std::array<double, 3>{node.pitch_deg, node.yaw_deg, node.roll_deg};
    f.def_guid = node.def_id;  // GatherableActorDef.Guid IS the def id
    f.gatherable_guid = node.gatherable_guid;
    f.interaction_def_id = node.interaction_def_id;
    // A growing plant: the placeable class, at the state it has now -- every
    // open and reopen built from here (the tick's fresh open, an idle reopen)
    // carries it.
    f.foliage_state = node.foliage_state;
    return f;
}

uint32_t GatherableActors::first_open_sequence(const ClientState& cs, uint32_t channel) {
    const auto it = cs.last_outgoing_reliable_chseq.find(channel);
    return aoc::net::NpcEmitter::first_open_sequence(
        it == cs.last_outgoing_reliable_chseq.end() ? std::nullopt : std::optional<uint16_t>(it->second));
}

void GatherableActors::deliver_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                                      const aoc::protocol::emit::BunchWriter& payload, ClientState::GatherableView& view,
                                      const GatherableNode& node, const char* what) {
    view.delivery = {};
    view.delivery.fragments =
        aoc::net::NpcEmitter::open_fragments(payload, /*split=*/0, channel, first_open_sequence(cs, channel));
    if (!sink_.deliver(cs, client_key, channel, view.delivery))
        spdlog::warn("[Gatherable] node {:#x}: {} reopen could not be sent to {}", node.actor.ObjectId, what,
                    client_key);
}

void GatherableActors::send_wakeup_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                                          const GatherableNode& node, const std::string& character_id,
                                          ClientState::GatherableView& view) {
    auto fields = fields_for(node);
    aoc::protocol::emit::GatherableWakeChanneling wake;
    const auto player_block = sink_.allocate_block(client_key);
    wake.interacting_pawn = {player_block.pawn, 60u, aoc::protocol::randomizer_for(player_block.pawn)};
    if (const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(character_id)) wake.channeler_guid = *guid;
    // 0x08000001, the same word InteractableChannelCodec::kHuntingIcStatus
    // gives a hunting carcass's own fresh channel-start -- the willow's
    // own wake-up capture sends exactly this (docs/gathering-wire.md
    // "The IC block, decoded").
    wake.status = aoc::protocol::emit::InteractableChannelCodec::kHuntingIcStatus;
    fields.wake_channeling = wake;
    aoc::protocol::emit::BunchWriter payload;
    aoc::protocol::emit::GatherableActorCodec::open_payload(fields, payload, nullptr, /*with_exports=*/false);
    deliver_reopen(cs, client_key, channel, payload, view, node, "wake-up");
}

void GatherableActors::send_wake_update(ClientState& cs, const std::string& client_key, uint32_t channel,
                                        const GatherableNode& node, const std::string& character_id) {
    const auto player_block = sink_.allocate_block(client_key);
    const aoc::protocol::emit::FIntrepidNetworkGUID interacting_pawn{
        player_block.pawn, 60u, aoc::protocol::randomizer_for(player_block.pawn)};
    std::array<uint32_t, 4> channeler_guid{};
    if (const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(character_id)) channeler_guid = *guid;
    aoc::protocol::emit::BunchWriter delta;
    aoc::protocol::emit::GatherableActorCodec::wake_update(
        node.actor, interacting_pawn, channeler_guid,
        aoc::protocol::emit::InteractableChannelCodec::kHuntingIcStatus, delta);
    if (!sink_.send_reliable(cs, client_key, channel, delta))
        spdlog::warn("[Gatherable] node {:#x}: wake update could not be sent to {}", node.actor.ObjectId,
                    client_key);
}

void GatherableActors::send_idle_reopen(ClientState& cs, const std::string& client_key, uint32_t channel,
                                        const GatherableNode& node, ClientState::GatherableView& view) {
    const auto fields = fields_for(node);  // no wake_channeling: the idle shape
    aoc::protocol::emit::BunchWriter payload;
    aoc::protocol::emit::GatherableActorCodec::open_payload(fields, payload, nullptr, /*with_exports=*/false);
    deliver_reopen(cs, client_key, channel, payload, view, node, "idle");
}

void GatherableActors::close_view(ClientState& cs, const std::string& client_key, uint64_t actor_id, const GatherableNode& node,
                                  ClientState::GatherableView& view) {
    const auto channel = sink_.acquire_channel(cs, actor_id);
    if (!channel) return;
    if (view.dormant) send_idle_reopen(cs, client_key, channel, node, view);
    sink_.close_and_release(cs, client_key, channel, actor_id);
}

bool GatherableActors::node_busy(uint64_t actor_id, const GatherableNode& node, const ::ClientTable& clients) const {
    if (!node.harvester.empty()) return true;
    for (const auto& [client_key, cs] : clients) {
        const auto view_it = cs.gatherable_views.find(actor_id);
        if (view_it == cs.gatherable_views.end()) continue;
        const auto& view = view_it->second;
        if (view.harvesting || (!view.dormant && !view.delivery.opened)) return true;
    }
    return false;
}

void GatherableActors::complete_despawn(uint64_t actor_id, ::ClientTable& clients) {
    const auto node_it = nodes_.find(actor_id);
    if (node_it == nodes_.end()) return;
    for (auto& [client_key, cs] : clients) {
        const auto view_it = cs.gatherable_views.find(actor_id);
        if (view_it == cs.gatherable_views.end()) continue;
        close_view(cs, client_key, actor_id, node_it->second, view_it->second);
        cs.gatherable_views.erase(view_it);
        cs.active_gatherable_views.erase(actor_id);
    }
    const auto* def = gathering_catalog_.gatherable_actor_def(node_it->second.def_id);
    spdlog::info("[Gatherable] node {:#x} ({}) despawned", actor_id, def ? def->name : "?");
    if (const auto cell = cells_.find(cell_of(node_it->second.x_cm, node_it->second.y_cm)); cell != cells_.end()) {
        std::erase_if(cell->second, [actor_id](const CellEntry& entry) { return entry.id == actor_id; });
        if (cell->second.empty()) cells_.erase(cell);
    }
    nodes_.erase(node_it);
    held_.erase(actor_id);
}

bool GatherableActors::send_respawn_update(ClientState& cs, const std::string& client_key, uint32_t channel,
                                           const GatherableNode& node, ClientState::GatherableView& view) {
    if (view.dormant) {
        send_idle_reopen(cs, client_key, channel, node, view);
        view.dormant = false;
    }
    const auto fields = fields_for(node);
    aoc::protocol::emit::BunchWriter payload;
    aoc::protocol::emit::GatherableActorCodec::respawn_update(fields, payload);
    return sink_.send_reliable(cs, client_key, channel, payload);
}

void GatherableActors::respawn_due(::ClientTable& clients) {
    const auto now = std::chrono::steady_clock::now();
    while (!respawn_clocks_.empty() && respawn_clocks_.top().first <= now) {
        const uint64_t actor_id = respawn_clocks_.top().second;
        respawn_clocks_.pop();
        const auto node_it = nodes_.find(actor_id);
        if (node_it == nodes_.end()) continue;
        auto& node = node_it->second;
        if (!node.gathered || !node.respawns || now < node.respawn_at) continue;
        node.gathered = false;
        for (auto& [client_key, cs] : clients) {
            const auto view_it = cs.gatherable_views.find(actor_id);
            if (view_it == cs.gatherable_views.end() || !view_it->second.shown_gathered) continue;
            // Out of range: left alone here, the tick's own catch-up
            // pass (Pass 1b) finishes this the moment this connection is
            // back in range -- see the comment above.
            if (!cs.position_current || !in_range(*cs.position_current, node)) continue;
            auto& view = view_it->second;
            const auto channel = sink_.acquire_channel(cs, actor_id);
            if (!channel) continue;
            if (send_respawn_update(cs, client_key, channel, node, view)) {
                view.close_at = now;
                view.shown_gathered = false;
            }
            cs.active_gatherable_views.sync(actor_id, view.dormant, view.shown_gathered);
        }
        spdlog::info("[Gatherable] node {:#x} respawned (UNVERIFIED wire shape)", actor_id);
    }
}

void GatherableActors::release_abandoned_harvests(::ClientTable& clients) {
    // Collected rather than despawned in place: `complete_despawn`
    // erases from `held_`, which this loop is still walking (item 1).
    std::vector<uint64_t> ready_to_despawn;
    for (auto held = held_.begin(); held != held_.end();) {
        const uint64_t actor_id = *held;
        const auto node_it = nodes_.find(actor_id);
        if (node_it == nodes_.end()) {
            held = held_.erase(held);
            continue;
        }
        auto& node = node_it->second;
        if (!node.harvester.empty()) {
            auto* cs = clients.find(node.harvester);
            const bool live = cs && cs->gathering && cs->gathering->node.gatherable_actor == actor_id;
            if (!live) {
                if (cs) {
                    const auto view_it = cs->gatherable_views.find(actor_id);
                    if (view_it != cs->gatherable_views.end()) view_it->second.harvesting = false;
                }
                spdlog::info("[Gatherable] node {:#x}: harvest by {} abandoned -- lock released", actor_id,
                            node.harvester);
                node.harvester.clear();
            }
        }
        // A `despawn` deferred while this node was busy (item 1): free
        // now that nothing -- a harvester (just released above, or
        // never held one) or a still-delivering view -- is busy on it
        // any more.
        if (node.despawn_pending && !node_busy(actor_id, node, clients)) ready_to_despawn.push_back(actor_id);
        held = node.harvester.empty() && !node.despawn_pending ? held_.erase(held) : std::next(held);
    }
    for (const auto actor_id : ready_to_despawn) complete_despawn(actor_id, clients);
}

}  // namespace aoc::net
