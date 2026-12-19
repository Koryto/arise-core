// ============================================================================
//  features/plots/net/plot_actors.cpp -- see plot_actors.h and docs/plot-actors.md.
// ============================================================================
#include "features/plots/net/plot_actors.h"
#include "features/plots/wire/plot_actor_emitter.h"
#include "net/emitters/commission_board_emitter.h"
#include "net/emitters/crafting_station_emitter.h"
#include "net/emitters/mailbox_emitter.h"
#include "net/emitters/turn_in_box_emitter.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/character_guid_codec.h"
#include "world/monster_population.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::world::PlotActorKind;

namespace {

// "<package>.<class>" -> the export names and ids a runtime open sends
// (NpcEmitter::build_class_payload derives them the same way: cdo is
// "Default__<class>", ids are asset_object_id of the path).
PlotActorClass class_of(const std::string& class_path) {
    const auto dot = class_path.rfind('.');
    PlotActorClass klass;
    klass.package_path = class_path.substr(0, dot);
    klass.cdo_name = "Default__" + (dot == std::string::npos ? std::string{} : class_path.substr(dot + 1));
    klass.package_id = NpcEmitter::asset_object_id(klass.package_path);
    klass.cdo_id = NpcEmitter::asset_object_id(klass.cdo_name + "@" + klass.package_path);
    return klass;
}

// An FGuid (StationGuid/BoardGuid, docs/plot-actors.md "RE finding B") for
// an actor no capture names one for: derived from the stable key, so it is
// the same after a restart. ponytail: retail's own value has no derivation
// evidence; nothing on the wire reads it back yet.
std::array<uint32_t, 4> guid_of(const std::string& key) {
    const auto lo = NpcEmitter::asset_object_id("plot-guid-a:" + key);
    const auto hi = NpcEmitter::asset_object_id("plot-guid-b:" + key);
    return {static_cast<uint32_t>(lo), static_cast<uint32_t>(lo >> 32), static_cast<uint32_t>(hi),
            static_cast<uint32_t>(hi >> 32)};
}

// A light's class as its open exports it (docs/plot-actors.md, "Building-state actors"). Every MasterLightActor class
// retail opens exports its CDO with checksum kMasterLightChecksum under its package, checksum 0. Retail's export ids
// (`package_id`, `cdo_id`) are carried from design/node-asset-definitions.json on the spawn so a light's open matches
// retail to the bit; a light without recorded ids falls back to path-derived ids (class_of).
PlotActorClass light_class(const aoc::world::PlotActorSpawn& spawn) {
    auto klass = class_of(spawn.class_path);
    klass.package_checksum = 0;
    klass.cdo_checksum = PlotActorEmitter::kMasterLightChecksum;
    klass.with_checksums = true;
    if (spawn.package_id != 0 && spawn.cdo_id != 0) {
        klass.package_id = spawn.package_id;
        klass.cdo_id = spawn.cdo_id;
    }
    return klass;
}

// A drop box is the legacy one (Aven's End's, Briarmoor's, the outposts' ArtisanPOI set's) when its population instance
// names the legacy IAD (make_commissions.py's rule; design/commissions.json turn_in_box.legacy.actor_def). That instance
// carries the IAD alone; a commission box's carries IAD, ICD and PID (design/plot-populations.json).
bool legacy_box(const aoc::world::PlotActorSpawn& spawn, const aoc::world::TurnInBoxClass& shape) {
    return shape.legacy_actor_def != 0 && static_cast<uint64_t>(spawn.commission.iad) == shape.legacy_actor_def;
}

// A node board's open as CommissionBoardEmitter builds it for C5's boards, from the spawn and the refs of its
// population instance.
CommissionBoardPlacement board_placement(const aoc::world::PlotActorSpawn& spawn, const FIntrepidNetworkGUID& actor) {
    CommissionBoardPlacement board;
    board.actor = actor;
    board.class_path = spawn.class_path;
    board.x_cm = spawn.x; board.y_cm = spawn.y; board.z_cm = spawn.z; board.yaw_deg = spawn.yaw_deg;
    // AActor::bReplicateMovement 1: 32 of the 33 captured node-board and drop-box opens send it; the one that does not
    // is revive pkt1351's NodeHunting (design generator:669, 'h2' 0).
    board.replicate_movement = true;
    // As C5 derives it (commissions.inl): the instance and the node, stable across restarts.
    board.board_guid = CommissionBoardEmitter::board_guid_for(static_cast<uint64_t>(spawn.pop_instance_id),
                                                              static_cast<uint64_t>(spawn.node_plot.node));
    // h23 CommissionBoardId.Guid, the t61 record, goes out on CommissionBoard_NodeArtisan_C alone. All 7 captures of that
    // class carry it (board_blocks.txt: pkt462 :84, pkt471 :122, metal pkt23082 :523, revive pkt536 :637, rogue pkt2074
    // :812 and pkt2139 :850, tankdying pkt3030 :1223); none of the 5 NodeDefault (pkt560 :150-163, 347 ACTOR bits),
    // 4 NodeHunting (pkt1351 :665-677) or 3 NodeMayoral (pkt2114 :985-997) captures does.
    if (spawn.class_path.ends_with(".CommissionBoard_NodeArtisan_C"))
        board.board_record = static_cast<uint64_t>(spawn.commission.definition);
    // AoCNodePlot at actor+4: the node, the plot and its base building, which CommissionBoardEmitter writes in the
    // 225-bit form. That is the form of every capture of a board or box standing on a plot, Wildport's level 3 ones
    // included (tankdying pkt3030 :1235, pkt3074 :1274, pkt2986 :1313, pkt2951 :1344, box pkt3138 :1375). The node-alone
    // 81-bit form of the same classes (pkt462 :96, pkt560 :173, boxes pkt1101 :311 and pkt479 :404) is a layout board's:
    // the Step 0 probe composed those four to Joeva's Layout_Flat_D layout set at level 4, and a spawn of
    // PlotPopulationCatalog::layout_spawns has plot and building 0, which the emitter writes in that form. Levels 1 and 2
    // are UNVERIFIED: no capture shows a plot board's NodePlot at either, so they are sent in the 225-bit form too.
    board.node = static_cast<uint64_t>(spawn.node_plot.node);
    board.plot = static_cast<uint64_t>(spawn.node_plot.plot);
    board.building = static_cast<uint64_t>(spawn.node_plot.building);
    board.interaction_def = static_cast<uint64_t>(spawn.commission.icd);  // h5 ICD_PID_CommissionBoard (the Mayoral board has its own)
    board.input = static_cast<uint64_t>(spawn.commission.pid);            // h14[0] PID (the Mayoral board has its own)
    return board;
}

// A node drop box's open as TurnInBoxEmitter builds it for C5's boxes. `shape` is design/commissions.json's turn_in_box:
// the class, its checksum and the legacy box's IC, which its population instance does not carry.
TurnInBoxPlacement box_placement(const aoc::world::PlotActorSpawn& spawn, const FIntrepidNetworkGUID& actor,
                                 const aoc::world::TurnInBoxClass& shape) {
    TurnInBoxPlacement box;
    box.actor = actor;
    box.class_path = shape.class_path;
    box.class_checksum = shape.class_checksum;
    box.x_cm = spawn.x; box.y_cm = spawn.y; box.z_cm = spawn.z; box.yaw_deg = spawn.yaw_deg;
    box.replicate_movement = true;  // as the board's above: pkt600, pkt1126, pkt3138 and the other 11 box captures send h2 = 1
    box.box_guid = TurnInBoxEmitter::box_guid_for(static_cast<uint64_t>(spawn.pop_instance_id),
                                                  static_cast<uint64_t>(spawn.node_plot.node));
    box.node = static_cast<uint64_t>(spawn.node_plot.node);
    box.plot = static_cast<uint64_t>(spawn.node_plot.plot);  // NodePlot at actor+12, 225 bits, a layout box's 81: see board_placement
    box.building = static_cast<uint64_t>(spawn.node_plot.building);
    box.actor_def = static_cast<uint64_t>(spawn.commission.iad);  // h23 InteractableActorDefId.Guid
    if (legacy_box(spawn, shape)) {
        // The legacy box's IC: h14 PID Interaction_Not_Set in mounted mode 2, no h5 ICD (joeva pkt600, board_blocks.txt:428).
        box.input = shape.legacy_input;
        box.mounted_interaction_mode = shape.legacy_mounted_interaction_mode;
    } else {
        // A commission box's IC: h5 ICD_PID_CommisionTurnInBox and h14 PID_CommisionTurnInBox (tankdying pkt3138 :1369-1370).
        box.interaction_def = static_cast<uint64_t>(spawn.commission.icd);
        box.input = static_cast<uint64_t>(spawn.commission.pid);
    }
    return box;
}

// A town mailbox's open as MailboxEmitter builds it: retail's class, IC and actor layout (test_mailbox_emitter), at the spawn's
// own place, with the spawn key's MailboxGuid.
MailboxPlacement mailbox_placement(const aoc::world::PlotActorSpawn& spawn, const FIntrepidNetworkGUID& actor) {
    MailboxPlacement mailbox;
    mailbox.actor = actor;
    mailbox.class_path = spawn.class_path;
    mailbox.x_cm = spawn.x; mailbox.y_cm = spawn.y; mailbox.z_cm = spawn.z; mailbox.yaw_deg = spawn.yaw_deg;
    mailbox.mailbox_guid = MailboxEmitter::mailbox_guid_for(spawn.key);
    return mailbox;
}

}  // namespace

PlotActors::PlotActors(const aoc::world::CityNodeCatalog& catalog, const aoc::world::NodeLayoutCatalog& layouts,
                       const NodePlots& plots, const aoc::world::PlotPopulationCatalog& populations,
                       const aoc::abilities::SkillTreeCatalog& skills, IPlotActorSink& sink, SpawnFilter skip,
                       PlotCommissions commissions, bool mailboxes_on, bool all_lights)
    : catalog_(catalog), layouts_(layouts), plots_(plots), populations_(populations), skills_(skills), sink_(sink),
      skip_(std::move(skip)), commissions_(std::move(commissions)), mailboxes_on_(mailboxes_on), all_lights_(all_lights) {
    if (!mailboxes_on_)
        spdlog::info("[PlotActors] AOC_MAIL=off: no mailbox stands");
    else if (populations_.entries_of_kind("mailbox") == 0)
        spdlog::warn("[PlotActors] design/plot-populations.json has no mailbox entry: it predates the mailbox kind -- copy it "
                     "from the repo's design/ to dist/Release/design (docs/mail.md); no mailbox stands");
    if (!all_lights_)
        spdlog::info("[PlotActors] AOC_BUILDING_LIGHTS=torch: of the buildings' lights only the torch stands");
    for (const auto guid : catalog_.keys_on_map(kMap)) sync(guid);
    stand_world_spawns();
    spdlog::info("[PlotActors] {} actor(s) on {}, {} of them mailboxes", actors_.size(), kMap, mailbox_count());
}

void PlotActors::stand_world_spawns() {
    size_t stood = 0;
    for (auto& spawn : populations_.world_spawns()) {
        if (skip_ && skip_(spawn)) {
            if (skipped_.insert("owned:" + spawn.class_path).second)
                spdlog::info("[PlotActors] skip {} (world): this server's own stands there", spawn.class_path);
            continue;
        }
        const auto actor = actor_of(spawn);
        actors_.insert_or_assign(actor.ObjectId, Actor{std::move(spawn), actor, 0, std::nullopt});
        ++stood;
    }
    if (stood) {
        world_stations_stood_ = true;
        cells_stale_ = true;
        spdlog::info("[PlotActors] stood {} world station(s)", stood);
    }
}

void PlotActors::sync(int64_t node_guid) {
    const auto* record = catalog_.record(node_guid);
    if (!record) return;
    // The level the sink holds now, kept as it was asked: stood_level hands it back to a reader that compares it with the level
    // it holds later (the table may load after the plots were stood).
    const auto sink_level = sink_.node_level(node_guid);
    stood_levels_.insert_or_assign(node_guid, sink_level);
    // The layout level the node's plots stand at (NodeLayoutCatalog::placed_level): a starting village lifted to
    // Crossroads by the minimum level keeps standing its level-0 plots, workers and trainers.
    const auto level = layouts_.placed_level(*record, sink_level);

    std::map<uint64_t, Actor> want;
    const auto add = [&](aoc::world::PlotActorSpawn&& spawn, uint8_t ordinal,
                         std::optional<aoc::world::NpcPlacement> npc = std::nullopt) {
        const auto actor = actor_of(spawn);
        want.insert_or_assign(actor.ObjectId, Actor{std::move(spawn), actor, ordinal, std::move(npc)});
    };
    // One spawn of the node's population, a plot's or the layout's: stood, or skipped with one log line per class and
    // reason.
    const auto stand = [&](aoc::world::PlotActorSpawn&& spawn) {
        // A node's commission boards and drop boxes stand like the stations, unless the switch is off, no drop box
        // shape was handed in, this server's own C5 board or box already stands there, or the emitter refuses the
        // open (commission_refusal). One log line per class and reason; a C5 duplicate's reason names its instance.
        if (spawn.kind == PlotActorKind::Board || spawn.kind == PlotActorKind::TurnInBox) {
            if (const auto why = commission_refusal(spawn); !why.empty()) {
                if (skipped_.insert(spawn.class_path + ": " + why).second)
                    spdlog::info("[PlotActors] skip {} at {:#x}: {}", spawn.class_path, node_guid, why);
                return;
            }
        }
        // A town mailbox: not while AOC_MAIL is off, and not when its emitter refuses the open.
        if (spawn.kind == PlotActorKind::Mailbox) {
            const auto why = !mailboxes_on_ ? std::string("AOC_MAIL=off")
                                            : MailboxEmitter::refusal(mailbox_placement(spawn, actor_of(spawn)));
            if (!why.empty()) {
                if (skipped_.insert(spawn.class_path + ": " + why).second)
                    spdlog::info("[PlotActors] skip {} at {:#x}: {}", spawn.class_path, node_guid, why);
                return;
            }
        }
        if (skip_ && skip_(spawn)) {
            if (skipped_.insert("owned:" + spawn.class_path).second)
                spdlog::info("[PlotActors] skip {} at {:#x}: this server's own stands there", spawn.class_path,
                             node_guid);
            return;
        }
        if (spawn.kind == PlotActorKind::Npc) {
            auto npc = sink_.plot_npc(spawn);
            if (!npc) {
                if (skipped_.insert(spawn.class_path).second)
                    spdlog::info("[PlotActors] skip npc {}: no dressing or no Blueprint for it", spawn.class_path);
                return;
            }
            add(std::move(spawn), 0, std::move(npc));
            return;
        }
        add(std::move(spawn), 0);
    };
    const auto plot_list = layouts_.plots(*record, level);
    for (const auto plot : plot_list) {
        // A station carries its base building's NodeModifications (PlotPopulationCatalog::spawns) and those of the
        // plot's finished expansions: a recipe whose BuildingModification predicate names an expansion's lists at the
        // plot's benches once that expansion is built, and not while it is still under construction (#1169).
        const auto expansion_mods = expansion_modifications(node_guid, plot);
        for (auto& spawn : populations_.spawns(*record, level, plot, plots_.state(node_guid, plot), skills_, layouts_)) {
            if (spawn.kind == PlotActorKind::Crafting || spawn.kind == PlotActorKind::Processing)
                for (const auto mod : expansion_mods)
                    if (std::find(spawn.modifications.begin(), spawn.modifications.end(), mod) == spawn.modifications.end())
                        spawn.modifications.push_back(mod);
            stand(std::move(spawn));
        }
    }
    // The boards and drop boxes the node's layout names, no plot's: Joeva's four stand at level 4 only
    // (PlotPopulationCatalog::layout_spawns). They retire with the rest of the node's actors, below, when the level
    // drops, and stand again under the same keys, so the same GUIDs, when it comes back.
    for (auto& spawn : populations_.layout_spawns(*record, level)) stand(std::move(spawn));

    // Building-state actors: the NLR items' scaffolds and lights, with exactly
    // the inputs NodeLayoutReplicators::apply_items feeds items() -- the base
    // building of every plot, even while an expansion is being built.
    std::map<int64_t, int64_t> buildings;
    for (const auto plot : plot_list) buildings[plot] = plots_.state(node_guid, plot).building;
    std::map<std::pair<int64_t, std::string>, uint8_t> ordinals;  // per plot and class
    for (auto& spawn : populations_.item_spawns(*record, level, NodeLayoutReplicators::kNodeCulture,
                                                NodeLayoutReplicators::kNodeSeason, sink_.plots(node_guid), buildings,
                                                layouts_)) {
        // Every MasterLightActor class design/node-asset-definitions.json marks "light" opens (light_class), unless
        // AOC_BUILDING_LIGHTS=torch keeps develop's old rule: the torch alone, one line per other class.
        if (spawn.kind == PlotActorKind::Light && !all_lights_ && !spawn.torch_default) {
            if (skipped_.insert(spawn.class_path).second)
                spdlog::info("[PlotActors] skip light {} (AOC_BUILDING_LIGHTS=torch)", spawn.class_path);
            continue;
        }
        const auto ordinal = ordinals[{spawn.node_plot.plot, spawn.class_path}]++;
        add(std::move(spawn), ordinal);
    }

    int retired = 0;
    for (auto it = actors_.begin(); it != actors_.end();) {
        if (it->second.spawn.node_plot.node != node_guid || want.count(it->first)) { ++it; continue; }
        retired_.insert_or_assign(it->first, std::move(it->second));
        it = actors_.erase(it);
        ++retired;
    }
    for (auto& [id, actor] : want) {
        // A station kept under its key whose StationModifications changed: every open view of it is reopened (tick).
        const Actor* before = nullptr;
        if (const auto live = actors_.find(id); live != actors_.end()) before = &live->second;
        else if (const auto old = retired_.find(id); old != retired_.end()) before = &old->second;
        if (before && before->spawn.modifications != actor.spawn.modifications) restated_.insert(id);
        retired_.erase(id);
        actors_.insert_or_assign(id, std::move(actor));
    }
    cells_stale_ = true;
    spdlog::info("[PlotActors] {:#x}: level {}, {} actor(s) wanted, {} retired", node_guid,
                 static_cast<unsigned>(level), want.size(), retired);
}

void PlotActors::node_changed(int64_t node_guid) { sync(node_guid); }

std::vector<int64_t> PlotActors::expansion_modifications(int64_t node, int64_t plot) const {
    std::vector<int64_t> out;
    for (const auto expansion : plots_.enabled_expansions(node, plot))
        for (const auto mod : sink_.expansion_modifications(static_cast<int64_t>(expansion)))
            if (std::find(out.begin(), out.end(), mod) == out.end()) out.push_back(mod);
    return out;
}

const PlotActors::Actor* PlotActors::actor_for_ic(const FIntrepidNetworkGUID& ic, uint64_t offset,
                                                  std::initializer_list<PlotActorKind> kinds) const {
    if (ic.ObjectId < offset) return nullptr;
    const auto it = actors_.find(ic.ObjectId - offset);
    if (it == actors_.end() || std::find(kinds.begin(), kinds.end(), it->second.spawn.kind) == kinds.end())
        return nullptr;
    const auto& actor = it->second.guid;
    if (actor.ServerId != ic.ServerId || actor.Randomizer != ic.Randomizer) return nullptr;
    return &it->second;
}

std::optional<PlotActors::Npc> PlotActors::npc_of(const Actor& actor) {
    const auto& spawn = actor.spawn;
    if (spawn.kind != PlotActorKind::Npc || !actor.npc || !actor.npc->interactable) return std::nullopt;
    auto interactable = actor.guid;
    interactable.ObjectId += NpcEmitter::kInteractableOffset;
    return Npc{actor.guid, interactable, spawn.node_plot.node, spawn.node_plot.plot, static_cast<uint64_t>(spawn.pop_instance_id)};
}

std::optional<PlotActors::Npc> PlotActors::npc_for_ic(const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, NpcEmitter::kInteractableOffset, {PlotActorKind::Npc});
    if (!found) return std::nullopt;
    return npc_of(*found);   // actor_for_ic matched ic to the actor's own IC: the same GUID, ServerId and Randomizer
}

std::optional<std::array<double, 3>> PlotActors::npc_position(uint64_t actor) const {
    const auto it = actors_.find(actor);
    if (it == actors_.end() || it->second.spawn.kind != PlotActorKind::Npc) return std::nullopt;
    return std::array<double, 3>{it->second.spawn.x, it->second.spawn.y, it->second.spawn.z};
}

std::optional<std::pair<PlotActors::Npc, double>> PlotActors::nearest_npc(
    const std::array<double, 3>& from, const std::function<bool(const Npc&)>& accept) const {
    std::optional<std::pair<Npc, double>> best;
    for (const auto& [id, actor] : actors_) {
        const auto npc = npc_of(actor);
        if (!npc) continue;
        const auto& spawn = actor.spawn;
        const auto distance = std::sqrt((spawn.x - from[0]) * (spawn.x - from[0]) + (spawn.y - from[1]) * (spawn.y - from[1]) +
                                        (spawn.z - from[2]) * (spawn.z - from[2]));
        if (best && distance >= best->second) continue;
        if (accept && !accept(*npc)) continue;
        best = std::make_pair(*npc, distance);
    }
    return best;
}

std::vector<PlotActors::Npc> PlotActors::npcs_at(int64_t node) const {
    std::vector<Npc> out;
    for (const auto& [id, actor] : actors_)   // actors_ is ordered by actor ObjectId
        if (actor.spawn.node_plot.node == node)
            if (const auto npc = npc_of(actor)) out.push_back(*npc);
    return out;
}

std::optional<uint8_t> PlotActors::stood_level(int64_t node) const {
    const auto it = stood_levels_.find(node);
    if (it == stood_levels_.end()) return std::nullopt;
    return it->second;
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> PlotActors::npc_actor(uint64_t actor) const {
    const auto it = actors_.find(actor);
    if (it == actors_.end() || it->second.spawn.kind != PlotActorKind::Npc) return std::nullopt;
    return it->second.guid;
}

bool PlotActors::npc_open(const ClientState& cs, uint64_t actor) const {
    const auto it = cs.plot_actors.views.find(actor);
    return it != cs.plot_actors.views.end() && it->second.delivery.opened;
}

std::optional<PlotActors::Board> PlotActors::board_for_ic(const FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, CommissionBoardEmitter::kInteractableOffset, {PlotActorKind::Board});
    if (!found) return std::nullopt;
    return board_of(*found);
}

std::optional<PlotActors::Board> PlotActors::board_for_key(const std::string& key) const {
    for (const auto& [id, actor] : actors_)
        if (actor.spawn.kind == PlotActorKind::Board && actor.spawn.key == key) return board_of(actor);
    return std::nullopt;
}

std::vector<PlotActors::Board> PlotActors::boards_at(int64_t node) const {
    std::vector<Board> out;
    for (const auto& [id, actor] : actors_)
        if (actor.spawn.kind == PlotActorKind::Board && actor.spawn.node_plot.node == node) out.push_back(board_of(actor));
    std::sort(out.begin(), out.end(), [](const Board& a, const Board& b) { return a.key < b.key; });
    return out;
}

std::optional<PlotActors::Box> PlotActors::box_for_ic(const FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, TurnInBoxEmitter::kInteractableOffset, {PlotActorKind::TurnInBox});
    if (!found) return std::nullopt;
    return box_of(*found);
}

std::optional<std::pair<PlotActors::Box, double>> PlotActors::nearest_box(const std::array<double, 3>& from) const {
    std::optional<std::pair<Box, double>> best;
    for (const auto& [id, actor] : actors_) {
        const auto& spawn = actor.spawn;
        if (spawn.kind != PlotActorKind::TurnInBox) continue;
        // x, y and z, as GameServer::distance_to_point measures the distance to C5's boxes.
        const auto distance = std::sqrt((spawn.x - from[0]) * (spawn.x - from[0]) +
                                        (spawn.y - from[1]) * (spawn.y - from[1]) +
                                        (spawn.z - from[2]) * (spawn.z - from[2]));
        if (!best || distance < best->second) best = std::make_pair(box_of(actor), distance);
    }
    return best;
}

std::optional<PlotActors::Station> PlotActors::station_for_actor(
    const aoc::protocol::emit::FIntrepidNetworkGUID& actor) const {
    auto ic = actor;
    ic.ObjectId += kInteractableComponentOffset;
    return station_for_ic(ic);
}

std::optional<PlotActors::Station> PlotActors::station_for_ic(
    const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, kInteractableComponentOffset, {PlotActorKind::Crafting, PlotActorKind::Processing});
    if (!found) return std::nullopt;
    const auto& spawn = found->spawn;
    return Station{found->guid, spawn.class_path, spawn.kind == PlotActorKind::Processing, job_key(*found), spawn.key,
                   spawn.node_plot.node, {spawn.x, spawn.y, spawn.z}};
}

std::optional<std::pair<PlotActors::Station, double>> PlotActors::nearest_station(const std::array<double, 3>& from,
                                                                                  bool processing) const {
    const Actor* nearest = nullptr;
    double best = 0;
    for (const auto& [id, actor] : actors_) {
        const auto& spawn = actor.spawn;
        if (spawn.kind != PlotActorKind::Processing && (processing || spawn.kind != PlotActorKind::Crafting)) continue;
        const auto distance = std::sqrt((spawn.x - from[0]) * (spawn.x - from[0]) +
                                        (spawn.y - from[1]) * (spawn.y - from[1]) +
                                        (spawn.z - from[2]) * (spawn.z - from[2]));
        if (nearest && distance >= best) continue;
        nearest = &actor;
        best = distance;
    }
    if (!nearest) return std::nullopt;
    const auto& spawn = nearest->spawn;
    return std::make_pair(Station{nearest->guid, spawn.class_path, spawn.kind == PlotActorKind::Processing, job_key(*nearest),
                                  spawn.key, spawn.node_plot.node, {spawn.x, spawn.y, spawn.z}},
                          best);
}

std::optional<std::set<std::string>> PlotActors::station_keys(int64_t node, int64_t plot) const {
    if (node == 0) {
        if (plot != 0 || !world_stations_stood_) return std::nullopt;
    } else if (!stood_levels_.contains(node)) {
        return std::nullopt;
    }
    std::set<std::string> keys;
    for (const auto& [id, actor] : actors_) {
        const auto& s = actor.spawn;
        if ((s.kind == PlotActorKind::Crafting || s.kind == PlotActorKind::Processing) &&
            static_cast<int64_t>(s.node_plot.node) == node && static_cast<int64_t>(s.node_plot.plot) == plot)
            keys.insert(job_key(actor));
    }
    return keys;
}

std::string PlotActors::job_key(const Actor& actor) const {
    // The job key leaves the population set out (a set swap must not orphan a job); the ordinal only tells apart
    // several stations of one class on one plot, and follows the spawn keys' order.
    const auto& spawn = actor.spawn;
    size_t ordinal = 0;
    for (const auto& [id, other] : actors_) {
        const auto& o = other.spawn;
        const bool station = o.kind == PlotActorKind::Crafting || o.kind == PlotActorKind::Processing;
        if (station && o.node_plot.node == spawn.node_plot.node && o.node_plot.plot == spawn.node_plot.plot &&
            o.class_path == spawn.class_path && o.key < spawn.key)
            ++ordinal;
    }
    auto key = fmt::format("station:{:x}:{:x}:{}", static_cast<uint64_t>(spawn.node_plot.node),
                           static_cast<uint64_t>(spawn.node_plot.plot), spawn.class_path);
    if (ordinal) key += fmt::format("#{}", ordinal);
    return key;
}

std::string PlotActors::commission_refusal(const aoc::world::PlotActorSpawn& spawn) const {
    // PlotActors' own reasons first: the switch, the drop box's shape (its class and the legacy IC are design data, not
    // the population instance's) and this server's own C5.
    if (!commissions_.on) return "config/crafting.json's commission_boards is off";
    const bool box = spawn.kind == PlotActorKind::TurnInBox;
    if (box && !commissions_.box) return "no drop box shape was handed in (design/commissions.json's turn_in_box)";
    // This server's own board or box already stands there: the instance, within StandingSpots' radius (the starting
    // areas' boards and boxes are in design/plot-populations.json too, 8 of them at their own spots, and the same
    // instance is placed at other nodes, where it is not a duplicate).
    if (commissions_.stands.stands(static_cast<uint64_t>(spawn.pop_instance_id), spawn.x, spawn.y))
        return fmt::format("this server's own {} {:#x} already stands there", box ? "drop box" : "board",
                           static_cast<uint64_t>(spawn.pop_instance_id));
    // Everything else is the emitter's to refuse, asked of the placement this spawn opens as (the same actor, the same
    // shape): the placement check build_open would throw from, out of `tick`.
    const auto actor = actor_of(spawn);
    return box ? TurnInBoxEmitter::refusal(box_placement(spawn, actor, *commissions_.box))
               : CommissionBoardEmitter::refusal(board_placement(spawn, actor));
}

FIntrepidNetworkGUID PlotActors::actor_of(const aoc::world::PlotActorSpawn& spawn) const {
    // Same key, same block (allocate_block is idempotent per key), so an actor that survives a change keeps its GUID
    // (and its open views).
    return NpcEmitter::mint(sink_.allocate_block("plot:" + spawn.key), 0, false).actor;
}

PlotActors::Board PlotActors::board_of(const Actor& actor) {
    const auto& spawn = actor.spawn;
    return Board{spawn.key,
                 spawn.class_path,
                 spawn.node_plot.node,
                 spawn.commission.definition,
                 CommissionBoardEmitter::board_guid_for(static_cast<uint64_t>(spawn.pop_instance_id),
                                                        static_cast<uint64_t>(spawn.node_plot.node)),
                 {spawn.x, spawn.y, spawn.z},
                 spawn.yaw_deg};
}

PlotActors::Box PlotActors::box_of(const Actor& actor) {
    const auto& spawn = actor.spawn;
    return Box{spawn.key, spawn.node_plot.node, {spawn.x, spawn.y, spawn.z}};
}

PlotActors::Mailbox PlotActors::mailbox_of(const Actor& actor) {
    const auto& spawn = actor.spawn;
    return Mailbox{spawn.key, actor.guid, spawn.node_plot.node, {spawn.x, spawn.y, spawn.z},
                   MailboxEmitter::mailbox_guid_for(spawn.key)};
}

std::optional<PlotActors::Mailbox> PlotActors::mailbox_for_ic(const FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, MailboxEmitter::kInteractableOffset, {PlotActorKind::Mailbox});
    if (!found) return std::nullopt;
    return mailbox_of(*found);
}

std::optional<PlotActors::Mailbox> PlotActors::mailbox_for_key(const std::string& key) const {
    for (const auto& [id, actor] : actors_)
        if (actor.spawn.kind == PlotActorKind::Mailbox && actor.spawn.key == key) return mailbox_of(actor);
    return std::nullopt;
}

size_t PlotActors::mailbox_count() const {
    return static_cast<size_t>(std::count_if(actors_.begin(), actors_.end(), [](const auto& entry) {
        return entry.second.spawn.kind == PlotActorKind::Mailbox;
    }));
}

std::optional<PlotActors::Scaffold> PlotActors::scaffold_for_ic(
    const aoc::protocol::emit::FIntrepidNetworkGUID& ic) const {
    const auto* found = actor_for_ic(ic, kInteractableComponentOffset, {PlotActorKind::Scaffold});
    if (!found) return std::nullopt;
    const auto& spawn = found->spawn;
    return Scaffold{found->guid, ic, spawn.node_plot, {spawn.x, spawn.y, spawn.z}};
}

PlotActors::Wake PlotActors::wake(ClientState& cs, const std::string& client_key, const Scaffold& scaffold,
                                  uint32_t& channel) {
    const auto live = actors_.find(scaffold.actor.ObjectId);
    const auto view_it = cs.plot_actors.views.find(scaffold.actor.ObjectId);
    if (live == actors_.end() || view_it == cs.plot_actors.views.end()) return Wake::Failed;
    auto& view = view_it->second;
    channel = sink_.acquire_channel(cs, scaffold.actor.ObjectId);
    if (!channel) return Wake::Failed;
    view.interacting = true;
    if (view.dormant) {
        // close_view's own reopen: never over a half-sent one, never while anything on the channel is unacknowledged.
        if (view.delivery.fragments.empty() && !view.delivery.opened) {
            if (cs.reliable_resend.pending_on(channel)) return Wake::Pending;
            // The reopen of a delivery carries the channel (f581): the player's pawn as InteractingPlayer.
            const auto pawn = sink_.pawn_guid(client_key);
            view.delivery.fragments =
                open_fragments(cs, live->second, channel, sink_.open_sequence(cs, channel), false, pawn);
            spdlog::info("[PlotActors] wake {} ch={} for {}: channel state h3/h9 {}", live->second.spawn.key, channel,
                         client_key, pawn ? "included" : "omitted (no pawn)");
        }
        if (!sink_.deliver(cs, client_key, channel, view.delivery)) return Wake::Pending;
        view.dormant = false;
        return Wake::Ready;
    }
    // Awake: Ready once the open (fresh, or a wake) is through.
    return view.delivery.opened ? Wake::Ready : Wake::Pending;
}

void PlotActors::release(ClientState& cs, const Scaffold& scaffold) {
    const auto it = cs.plot_actors.views.find(scaffold.actor.ObjectId);
    if (it == cs.plot_actors.views.end()) return;
    it->second.interacting = false;
    it->second.close_at = std::chrono::steady_clock::now();
    // The delivery took the crate while the view was held (refresh_scaffolds skips a held view): reopen it
    // once dormant, so UseConstructionCrate goes away with the crate.
    it->second.refresh = true;
}

void PlotActors::refresh_scaffolds(ClientState& cs) const {
    for (auto& [id, view] : cs.plot_actors.views) {
        const auto it = actors_.find(id);
        if (it != actors_.end() && it->second.spawn.kind == PlotActorKind::Scaffold && !view.interacting)
            view.refresh = true;
    }
}

void PlotActors::refresh_node_stations(ClientState& cs, int64_t node_id) const {
    for (auto& [id, view] : cs.plot_actors.views) {
        const auto it = actors_.find(id);
        if (it == actors_.end() || view.interacting) continue;
        const auto kind = it->second.spawn.kind;
        if ((kind == PlotActorKind::Crafting || kind == PlotActorKind::Processing) &&
            it->second.spawn.node_plot.node == node_id) {
            view.refresh = true;
        }
    }
}

std::vector<BunchWriter> PlotActors::open_fragments(const ClientState& cs, const Actor& actor, uint32_t channel,
                                                    uint32_t sequence, bool with_exports,
                                                    const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& channeler_pawn) const {
    const auto& spawn = actor.spawn;
    if (spawn.kind == PlotActorKind::Npc) {
        // A creature's open, the shape every population NPC has (NpcEmitter::build_monster_open); `mint` from the
        // actor's own block base gives back the GUIDs sync() took the actor from. Always with exports: an NPC is
        // never reopened dormant.
        const auto viewer = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        const auto guids = NpcEmitter::mint(aoc::protocol::PlayerNetGuidBlock{actor.guid.ObjectId}, 6,
                                            aoc::world::placement_has_appearance(*actor.npc));
        return NpcEmitter::build_monster_open(*actor.npc, guids, channel, std::nullopt, sequence,
                                              viewer ? &*viewer : nullptr);
    }
    if (spawn.kind == PlotActorKind::Board || spawn.kind == PlotActorKind::TurnInBox) {
        // CommissionBoardEmitter's and TurnInBoxEmitter's own opens. Their structure (bunch layout, exports, property
        // order) is held to the protocol observations by test_commission_emitters, which sets retail's class_default_id and
        // class_package_id explicitly to compare bits; here both stay 0, so NpcEmitter::asset_object_id derives the
        // class and package ObjectIds from the paths. The IC's class is exported on every fresh open, the
        // PersistentLevel and AoCNodePlot with it: the 09-29 open of a plot board named the IC's class in its dynamic
        // IC block without exporting it, and the client's content-block header reader closes a connection on a class
        // guid it cannot resolve (protocol notes). The viewer is in both IC maps, as a
        // station's and C5's boards' are; `with_exports` false is the dormant view's reopen, as every kind here.
        CraftingStationMaps maps;
        maps.viewer = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        maps.array_key = kPlotLiveArrayKey;
        if (spawn.kind == PlotActorKind::Board)
            return CommissionBoardEmitter::build_open(board_placement(spawn, actor.guid), channel, sequence, maps,
                                                      with_exports);
        return TurnInBoxEmitter::build_open(box_placement(spawn, actor.guid, *commissions_.box), channel, sequence, maps,
                                            with_exports);
    }
    if (spawn.kind == PlotActorKind::Mailbox) {
        // MailboxEmitter's open (test_mailbox_emitter holds it to retail's two), the class and package ids derived from the
        // paths; the viewer in both IC maps, as a board's; `with_exports` false is the dormant view's reopen.
        CraftingStationMaps maps;
        maps.viewer = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        maps.array_key = kPlotLiveArrayKey;
        return MailboxEmitter::build_open(mailbox_placement(spawn, actor.guid), channel, sequence, maps, with_exports);
    }
    if (spawn.kind == PlotActorKind::Scaffold || spawn.kind == PlotActorKind::Light) {
        const auto& reg = *spawn.registration;
        if (spawn.kind == PlotActorKind::Light) {
            PlotLightOpen light;
            light.actor = actor.guid;
            light.klass = light_class(spawn);
            light.x_cm = spawn.x; light.y_cm = spawn.y; light.z_cm = spawn.z; light.yaw_deg = spawn.yaw_deg;
            return PlotActorEmitter::build_open(light, channel, sequence, with_exports);
        }
        PlotScaffoldOpen scaffold;
        scaffold.actor = actor.guid;
        scaffold.one_wide = spawn.class_path.find("1Wide") != std::string::npos;
        scaffold.x_cm = spawn.x; scaffold.y_cm = spawn.y; scaffold.z_cm = spawn.z; scaffold.yaw_deg = spawn.yaw_deg;
        scaffold.guid = guid_of(spawn.key);
        scaffold.layout = {spawn.node_plot.node, reg.owner,      reg.secondary,
                           reg.array_index,      reg.asset_set,  static_cast<int32_t>(reg.set_index),
                           reg.definition};
        scaffold.node_plot = spawn.node_plot;
        // The viewer is always in the IC's maps (Inspect); UseConstructionCrate only while the viewer carries a
        // crate the project still lacks.
        const auto crates = plots_.missing_crates(plots_.state(spawn.node_plot.node, spawn.node_plot.plot));
        const bool carries = !crates.empty() && sink_.carries_crate(cs, crates);
        scaffold.viewer_guid = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        scaffold.carries_crate = carries;
        scaffold.channeler_pawn = channeler_pawn;
        spdlog::info("[PlotActors] scaffold {} for {}: {} wanted crate(s), {}", spawn.class_path, cs.char_id,
                     crates.size(), carries ? "carries one, UseConstructionCrate visible" : "no crate on the back");
        return PlotActorEmitter::build_open(scaffold, channel, sequence, with_exports);
    }
    PlotStationOpen station;
    station.actor = actor.guid;
    station.klass = class_of(spawn.class_path);
    station.x_cm = spawn.x; station.y_cm = spawn.y; station.z_cm = spawn.z; station.yaw_deg = spawn.yaw_deg;
    station.processing = spawn.kind == PlotActorKind::Processing;
    station.station_guid = guid_of(spawn.key);
    station.dynamic_recipe_sets = sink_.node_relic_recipe_sets(spawn.node_plot.node);
    station.modifications = spawn.modifications;
    for (const auto mod_id : sink_.node_relic_modifications(spawn.node_plot.node)) {
        if (std::find(station.modifications.begin(), station.modifications.end(), mod_id) ==
            station.modifications.end()) {
            station.modifications.push_back(mod_id);
        }
    }
    station.node_plot = spawn.node_plot;
    station.viewer_guid = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
    return PlotActorEmitter::build_open(station, channel, sequence, with_exports);
}

bool PlotActors::close_view(ClientState& cs, const std::string& client_key, const Actor& actor,
                            PlotActorViews::View& view) {
    const auto id = actor.guid.ObjectId;
    const auto channel = sink_.acquire_channel(cs, id);
    if (!channel) return false;
    if (view.dormant) {
        // Started once and continued on later ticks if the send stalls, never
        // rebuilt over a half-sent one (same channel, same sequence).
        if (view.delivery.fragments.empty() && !view.delivery.opened) {
            // Not while anything this channel was sent is unacknowledged: with
            // the Dormancy close lost, the reopen and close behind it are
            // queued by the client and freed unread once the resent close
            // lands (NodeLayoutReplicators' same guard, population_channels.h).
            if (cs.reliable_resend.pending_on(channel)) return false;
            view.delivery.fragments = open_fragments(cs, actor, channel, sink_.open_sequence(cs, channel), false);
        }
        if (!sink_.deliver(cs, client_key, channel, view.delivery)) return false;
    }
    spdlog::info("[PlotActors] close {} {} ch={} -> {}", actor.spawn.class_path, actor.spawn.key, channel, client_key);
    sink_.close_and_release(cs, client_key, channel, id);
    return true;
}

uint64_t PlotActors::cell_of(double x, double y) const {
    const auto cx = static_cast<int32_t>(std::floor(x / cells_side_));
    const auto cy = static_cast<int32_t>(std::floor(y / cells_side_));
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

const std::vector<uint64_t>& PlotActors::ids_near(double x, double y, double radius_cm) {
    const double side = std::max(radius_cm, 1.0);
    if (cells_stale_ || side != cells_side_) {
        cells_.clear();
        cells_side_ = side;
        for (const auto& [id, actor] : actors_) cells_[cell_of(actor.spawn.x, actor.spawn.y)].push_back(id);
        cells_stale_ = false;
    }
    near_.clear();
    const uint64_t center = cell_of(x, y);
    const auto cx = static_cast<uint32_t>(center >> 32), cy = static_cast<uint32_t>(center);
    // Offset the packed integer coordinates: adding a radius in world space can round past the neighboring cell.
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy) {
            const uint64_t key = (static_cast<uint64_t>(cx + static_cast<uint32_t>(dx)) << 32) |
                                 (cy + static_cast<uint32_t>(dy));
            if (const auto it = cells_.find(key); it != cells_.end())
                near_.insert(near_.end(), it->second.begin(), it->second.end());
        }
    std::sort(near_.begin(), near_.end());
    return near_;
}

void PlotActors::tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_tick_) return;
    next_tick_ = now + std::chrono::milliseconds(tick_ms);
    if (actors_.empty() && retired_.empty()) return;

    // A station whose StationModifications a sync changed: every view of it is reopened, dormant or once it is (Pass 1),
    // with the list as it is now.
    if (!restated_.empty()) {
        for (auto& client : clients)
            for (auto& [id, view] : client.second.plot_actors.views)
                if (restated_.count(id)) view.refresh = true;
        restated_.clear();
    }

    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        const auto& pos = *cs.position_current;
        // Squared distances: this runs for every viewer over every plot actor, and std::hypot was the pass's largest
        // libm cost (perf, 2026-10-31). Compared against squared radii, the answer is the same.
        const auto dist_sq = [&pos](const Actor& a) {
            const double dx = a.spawn.x - pos[0], dy = a.spawn.y - pos[1];
            return dx * dx + dy * dy;
        };
        const auto close_radius = radius_cm * aoc::world::MonsterPopulation::kCloseRadiusScale;
        const double close_radius_sq = close_radius * close_radius, radius_sq = radius_cm * radius_cm;

        sink_.reclaim_channels(cs);

        // Pass 0: retired actors, and viewers beyond 1.25x the radius. Never
        // mid-delivery: an unopened, non-dormant view is Pass 1's to finish.
        for (auto it = cs.plot_actors.views.begin(); it != cs.plot_actors.views.end();) {
            auto& view = it->second;
            if (!view.dormant && !view.delivery.opened) { ++it; continue; }
            if (view.interacting) { ++it; continue; }
            const auto live = actors_.find(it->first);
            const auto old = live == actors_.end() ? retired_.find(it->first) : retired_.end();
            if (live == actors_.end() && old == retired_.end()) { ++it; continue; }
            const auto& actor = live != actors_.end() ? live->second : old->second;
            if (live != actors_.end() && dist_sq(actor) <= close_radius_sq) { ++it; continue; }
            if (close_view(cs, client_key, actor, view)) it = cs.plot_actors.views.erase(it);
            else ++it;
        }

        // A full ack window holds every send below (world_traffic_window.h).
        if (!cs.world_traffic_ready(client_key)) continue;

        // Pass 1: push a delivery in flight; the Dormancy close is owed the
        // tick after it settles.
        for (auto& [id, view] : cs.plot_actors.views) {
            if (view.dormant && view.refresh) {
                // The wake reopen close_view and wake send (no exports), with the viewer's crate as it is now;
                // the Dormancy close follows once it settles, as after any open.
                const auto live = actors_.find(id);
                const auto channel = live == actors_.end() ? 0 : sink_.acquire_channel(cs, id);
                if (!channel || cs.reliable_resend.pending_on(channel)) continue;
                view.delivery = {};
                view.delivery.fragments = open_fragments(cs, live->second, channel, sink_.open_sequence(cs, channel), false);
                view.dormant = false;
                view.refresh = false;
                spdlog::info("[PlotActors] wake {} ch={} for {}: the crate on the back changed", live->second.spawn.key,
                             channel, client_key);
                if (sink_.deliver(cs, client_key, channel, view.delivery)) view.close_at = now;
                continue;
            }
            if (view.dormant) continue;
            // An NPC is never put to sleep: it stays awake until it is closed outright.
            if (const auto kind = actors_.find(id); kind != actors_.end() && kind->second.spawn.kind == PlotActorKind::Npc &&
                                                    view.delivery.opened)
                continue;
            const auto channel = sink_.acquire_channel(cs, id);
            if (!channel) continue;
            if (!view.delivery.opened) {
                if (view.delivery.fragments.empty()) continue;
                if (sink_.deliver(cs, client_key, channel, view.delivery)) view.close_at = now;
                continue;
            }
            if (view.interacting || now < view.close_at) continue;
            if (sink_.close_dormancy(cs, client_key, channel)) {
                view.delivery = {};
                view.dormant = true;
            }
        }

        // Pass 2: actors newly in range, fresh open with exports (a view
        // that went dormant still exists and is left alone).
        int opened = 0;
        for (const uint64_t id : ids_near(pos[0], pos[1], radius_cm)) {
            const auto& actor = actors_.at(id);
            if (cs.plot_actors.views.count(id) || dist_sq(actor) > radius_sq) continue;
            const auto channel = sink_.acquire_channel(cs, id);
            if (!channel) continue;
            auto& view = cs.plot_actors.views[id];
            // A light class already exported on this connection goes out bare
            // (f1046); everything else always carries its exports.
            const bool with_exports =
                actor.spawn.kind != PlotActorKind::Light || cs.plot_actors.light_classes_exported.insert(actor.spawn.class_path).second;
            view.delivery.fragments = open_fragments(cs, actor, channel, sink_.open_sequence(cs, channel), with_exports);
            spdlog::debug("[PlotActors] open {} {:#x}/{:#x} {} ch={} -> {}", actor.spawn.class_path,
                          actor.spawn.node_plot.node, actor.spawn.node_plot.plot, actor.spawn.key, channel, client_key);
            if (sink_.deliver(cs, client_key, channel, view.delivery)) view.close_at = now;
            if (++opened >= opens_per_tick) break;
        }
    }

    // A retired actor nobody has a view of any more can go.
    for (auto it = retired_.begin(); it != retired_.end();) {
        const auto id = it->first;
        const bool viewed = std::any_of(clients.begin(), clients.end(),
                                        [id](const auto& c) { return c.second.plot_actors.views.count(id) > 0; });
        it = viewed ? std::next(it) : retired_.erase(it);
    }
}

}  // namespace aoc::net
