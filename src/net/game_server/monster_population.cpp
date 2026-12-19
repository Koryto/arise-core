// Out-of-line GameServer members split from monster_population.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/covered_spawn_policy.h"
#include "world/population_hunting_mix.h"
#include "world/population_placements.h"
#include "world/sephillion_gate_policy.h"
#include "world/settlement_wildlife_gate.h"
#include "world/water_spawn_filter.h"
#include "world/within_radius.h"
#include "features/live_rates/data/live_rates.h"

namespace {

constexpr double kAlwaysRelevantOpenRadiusCm = 35000.0;

bool is_always_relevant_actor(const aoc::world::NpcPlacement& placement) noexcept {
    return placement.boss || placement.world_boss_tuned ||
           (placement.monster_definition && placement.monster_definition->always_relevant);
}

double actor_open_radius_cm(const aoc::world::NpcPlacement& placement, double base_radius_cm) noexcept {
    return is_always_relevant_actor(placement) ? std::max(base_radius_cm, kAlwaysRelevantOpenRadiusCm)
                                               : base_radius_cm;
}

}  // namespace

   // world.json's own, which the world objects open within
/// How far another player's body, its pet and its zones are opened on a connection: the world objects' radius unless
/// AOC_PLAYER_RADIUS_CM asks for retail's own, its ReplicationGraph's PlayerNetRelevancyRadius of 110 m at the
/// Balanced tier (docs/world-partition-and-relevancy.md). Who sees whom grows with the square of the players in reach
/// (local load test, 2026-11-04: 117 ms a pass for 600 players in one place at 250 m).
double GameServer::player_radius_cm() const {
    static const double asked = static_cast<double>(aoc::config::dev_settings::uint("AOC_PLAYER_RADIUS_CM"));
    if (relevancy_tiers_on())
        if (const double tiered = relevancy_tiers_.radii().player_cm; tiered > 0) return tiered;
    return asked > 0 ? asked : world_object_radius_cm_;
}


/// AOC_RELEVANCY_TIERS (features/relevancy/data/relevancy_tiers.h): the radii stepped by the combat loop's load.
bool GameServer::relevancy_tiers_on() {
    static const bool on = aoc::config::dev_settings::flag("AOC_RELEVANCY_TIERS");
    return on;
}

   // the pass before this one, as `combat_loop` timed it

/// The creatures' radius the tier sets, or the one the population was loaded with when it sets none.
double GameServer::tiered_population_radius_cm() const {
    const double tiered = relevancy_tiers_.radii().character_cm;
    return tiered > 0 ? tiered : population_file_radius_cm_;
}


/// The last pass's time into the switch, and a step's radii into force: at the start of a pass under `client_mu_`, so
/// every reader of the radii -- this pass's opens and closes, a chat command on the receive path -- sees one value.
void GameServer::settle_relevancy_tier() {
    if (!relevancy_tiers_on() || !population_initialized_ || last_pass_ms_ <= 0) return;
    const double now_s = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!relevancy_tiers_.pass(last_pass_ms_, now_s)) return;
    population_radius_cm_ = tiered_population_radius_cm();
    spdlog::warn("[Relevancy] the combat loop's passes averaged {:.1f} ms over the last window: tier {}, other players "
                 "within {:.0f} m, creatures within {:.0f} m", relevancy_tiers_.last_mean_ms(),
                 aoc::relevancy::name_of(relevancy_tiers_.tier()), player_radius_cm() / 100.0, population_radius_cm_ / 100.0);
}

uint64_t GameServer::population_cell_key(int64_t cx, int64_t cy) {
    return (static_cast<uint64_t>(cx) << 32) ^ (static_cast<uint64_t>(cy) & 0xffffffffULL);
}

uint64_t GameServer::population_cell(double x, double y, double cell_cm) {
    return population_cell_key(static_cast<int64_t>(std::floor(x / cell_cm)),
                               static_cast<int64_t>(std::floor(y / cell_cm)));
}

GameServer::PopulationPoint GameServer::population_position(uint64_t actor,
                                                            const aoc::world::NpcPlacement& placement) const {
    if (const auto* npc = npc_combat_.find(actor)) return {npc->x, npc->y, npc->z};
    return {placement.x_cm, placement.y_cm, placement.z_cm};
}

bool GameServer::population_within(uint64_t actor, const aoc::world::NpcPlacement& placement,
                                   const std::array<double, 3>& at, double radius) const {
    constexpr double drift = aoc::world::NpcCombatWorld::kDriftCm;
    if (!npc_combat_.drifted(actor)) {
        if (radius > drift && aoc::world::within_radius(placement, at, radius - drift)) return true;
        if (!aoc::world::within_radius(placement, at, radius + drift)) return false;
    }
    return aoc::world::within_radius(population_position(actor, placement), at, radius);
}

void GameServer::population_list_drifted() {
    population_drifted_.clear();
    const bool use_index = population_index_.valid() && population_index_.size() == population_actors_.size();
    for (const auto actor : npc_combat_.drifted()) {
        const auto* npc = npc_combat_.find(actor);
        if (!npc) continue;
        const std::pair<const uint64_t, PopulationActor>* entry = nullptr;
        if (use_index) {
            entry = static_cast<const std::pair<const uint64_t, PopulationActor>*>(population_index_.find(actor));
        } else if (const auto it = population_actors_.find(actor); it != population_actors_.end()) {
            entry = &*it;
        }
        if (entry) population_drifted_.emplace_back(entry, PopulationPoint{npc->x, npc->y, npc->z});
    }
}

// The creatures `tick_monster_population`'s open pass asks of one connection
// (`activity.near_players_only`): every one whose live position is within the
// open radius of where the player stands -- the pass's own radius test --
// and every one the connection has an in-flight (not yet opened) view or an
// attached-character link for, in actor order, as the pass over every actor
// met them. Already-opened views without attached-character links are skipped
// before sorting and deduplication.
void GameServer::population_open_candidates(const ClientState& cs, std::vector<const std::pair<const uint64_t, PopulationActor>*>& out) {
    out.clear();
    if (!cs.position_current || population_actors_.empty()) return;
    constexpr double drift = aoc::world::NpcCombatWorld::kDriftCm;
    const double cell = std::max(population_radius_cm_ + drift, 1000.0);
    if (!population_index_.matches(population_actors_.size(), cell)) {
        std::vector<aoc::world::PopulationRelevancyIndex::Entry> entries;
        entries.reserve(population_actors_.size());
        population_always_relevant_.clear();
        for (const auto& item : population_actors_) {
            entries.push_back({item.first, item.second.placement.x_cm, item.second.placement.y_cm, &item});
            if (is_always_relevant_actor(item.second.placement)) population_always_relevant_.push_back(&item);
        }
        population_index_.rebuild(cell, entries);
    }
    const bool has_attached = !attached_characters_.empty();
    const auto needs_visit = [&](uint64_t actor) -> bool {
        const auto it = cs.population_views.find(actor);
        if (it == cs.population_views.end() || !it->second.opened) return true;
        return has_attached && attached_characters_.linked(actor);
    };
    const auto& at = *cs.position_current;
    population_raw_candidates_.clear();
    population_index_.collect_within(at[0], at[1], population_radius_cm_ + drift,
                                     population_raw_candidates_, needs_visit);
    out.reserve(population_raw_candidates_.size() + population_always_relevant_.size() + 16);
    for (const void* raw : population_raw_candidates_) {
        out.push_back(static_cast<const std::pair<const uint64_t, PopulationActor>*>(raw));
    }
    for (const auto* entry : population_always_relevant_) {
        if (!needs_visit(entry->first)) continue;
        const double open_radius = actor_open_radius_cm(entry->second.placement, population_radius_cm_);
        if (population_within(entry->first, entry->second.placement, at, open_radius)) {
            out.push_back(entry);
        }
    }
    for (const auto& [entry, point] : population_drifted_) {
        const double open_radius = actor_open_radius_cm(entry->second.placement, population_radius_cm_);
        if (!aoc::world::within_radius(point, at, open_radius)) continue;
        if (!needs_visit(entry->first)) continue;
        out.push_back(entry);
    }
    for (const auto& [actor, view] : cs.population_views) {
        if (view.opened && (!has_attached || !attached_characters_.linked(actor))) continue;
        if (const void* raw = population_index_.find(actor)) {
            out.push_back(static_cast<const std::pair<const uint64_t, PopulationActor>*>(raw));
        }
    }
    // A totem stood at the spawn is not near a player who pulled its owner. It is still a candidate while that owner
    // is: the view follows the hand, not the spawn point.
    if (has_attached) {
        const auto owners = out.size();
        for (size_t i = 0; i < owners; ++i) {
            const auto tree = attached_characters_.tree_of(out[i]->first);
            if (!tree) continue;
            if (const void* raw = population_index_.find(tree)) {
                out.push_back(static_cast<const std::pair<const uint64_t, PopulationActor>*>(raw));
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->first < b->first; });
    out.erase(std::unique(out.begin(), out.end()), out.end());
}


// Gives every placement of `population`, and every respawn alternative, the
// alignments its population record adds ahead of its class's
// (design/population-alignment-overrides.json, world/population_alignments.h):
// retail's PopulationInstance AlignmentOverridesIds, which the client adds to
// a spawned actor before its class's StartingAlignments (protocol-ref). What
// makes a quest giver's Goblin friendly or a Befallen Forge skeleton its
// forge's. Read on each call (595 records; the world load and the first
// `!event`/`!boss` are the only callers), so no state is shared between the
// population loader and the chat commands; a missing file leaves every
// creature its class's alignments only, as before.
void GameServer::apply_spawn_alignments(aoc::world::MonsterPopulation& population, const char* what) {
    const auto path = config_.design_directory / "population-alignment-overrides.json";
    const auto alignments = aoc::world::PopulationAlignments::load(path);
    if (alignments.empty()) {
        spdlog::warn("[Population] No spawn alignments read from {} ({}): {} holds its classes' alignments only",
                     path.string(), alignments.problem(), what);
        return;
    }
    if (!alignments.problem().empty())
        spdlog::warn("[Population] {} was not read whole: {}", path.string(), alignments.problem());
    const auto applied = alignments.apply(population);
    spdlog::info("[Population] Spawn alignments for {}: {} placements and {} respawn alternatives hold their spawn "
                 "record's ahead of their class's ({} placements without guids), of {} records in {}",
                 what, applied.placements, applied.alternatives, applied.without_guids, alignments.size(),
                 path.string());
}


// The populations `!event` and `!boss` stand up, read on the first use of either and kept in `event_population_`: events.json
// with its spawns' alignments (`apply_spawn_alignments`) and the rare-spawn tag its spawn records give a creature
// Cached CacheDB placements / aggro-radius overrides / rare-spawn tags (design/population-placements.json).
const aoc::world::PopulationPlacements& GameServer::ensure_population_placements() {
    if (!population_placements_) {
        const auto placements_path = config_.design_directory / "population-placements.json";
        auto loaded = aoc::world::PopulationPlacements::load(placements_path);
        if (loaded.empty())
            spdlog::warn("[Population] No placements read from {} ({})", placements_path.string(), loaded.problem());
        else if (!loaded.problem().empty())
            spdlog::warn("[Population] {} was not read whole: {}", placements_path.string(), loaded.problem());
        population_placements_ = std::make_shared<const aoc::world::PopulationPlacements>(std::move(loaded));
    }
    return *population_placements_;
}

// (design/population-placements.json, docs/monster-population.md, "The rare-spawn tag"). The tag and CacheDB aggro
// overrides are applied without refacing (`mark_rare_spawns` + `apply_aggro_overrides`, not `apply`), so an event keeps
// the yaw its file was written with while matching retail's per-spawn aggro radii (#1427). A placements file that reads
// empty leaves nobody marked and is said so, and the command goes on.
void GameServer::ensure_event_population() {
    if (event_population_) return;
    auto events = aoc::world::MonsterPopulation::load(
        aoc::util::resolve_config_file("monsters/populations/events.json"),
        monster_spawns_.catalog(config_.monster_blueprints));
    // The event attackers' Event_Attacker and the like, as the world's spawns get theirs.
    apply_spawn_alignments(events, "events.json");
    const auto& placements = ensure_population_placements();
    if (!placements.empty()) {
        const auto marked = placements.mark_rare_spawns(events);
        const auto aggro = placements.apply_aggro_overrides(events);
        const auto leash = placements.apply_leash_overrides(events);
        spdlog::info("[Population] Event placements: {} of {} carry rare-spawn tag, {} carry aggro override, {} carry leash override",
                     marked, events.placements.size(), aggro, leash);
    }
    event_population_ = std::make_shared<const aoc::world::MonsterPopulation>(std::move(events));
}


// Stamps `placement` with this creature's own carcass-interaction ids,
// looked up by its population asset record id (`definition_guid`). A reroll draws its replacement placement
// from `population_alternatives_`, which never carries these ids (only
// `candidate.placements` does at load), so this runs again here rather than
// being trusted to survive the copy.
void GameServer::stamp_hunting_ids(aoc::world::NpcPlacement& placement) {
    if (placement.archetype.rfind("Hunting_", 0) != 0) return;
    if (const auto* ids = catalogs_.hunting_interactions(config_.design_directory)
            .find(placement.definition_guid)) {
        placement.hunting_interactable_component_def = ids->component_def_id;
        placement.hunting_interactable_player_def = ids->player_interaction_def_id;
    } else if (hunting_ic_missing_.insert(placement.archetype).second) {
        spdlog::warn("[Hunting] {}: no carcass interaction ids in "
                     "hunting-interactions.json; its carcass offers no interaction",
                     placement.archetype);
    }
}


// The nine RiverlandsPoP curves (design/dynamic-level-curves.json), kept by
// this server's design library with its other catalogs
// (DesignLibrary::dynamic_levels): one table per server, never one for the
// process, so a second server in the process reads its own directory. A file
// that is missing or cannot be read is an empty table, said once: rows stay
// at the level they rolled, which is what develop did before the curves were
// exported.
const aoc::world::DynamicLevelTable& GameServer::dynamic_level_table() {
    return catalogs_.dynamic_levels(config_.design_directory);
}

// Level = rolled base + curve(owning node's level). A row with no curve, or
// whose node levels are not loaded yet, is left as rolled. Idempotent: a
// second call reads level_base, so a node-level change replaces the offset.
//
// A row on no node's layout (`NpcPlacement::dynamic_by_zone`) is owned by the
// node whose ZOI is painted at its point (design/creature-zones.json ->
// design/zois.json city_node_id), the zone retail settles a creature in when
// it spawns (ANPCCharacter protocol-ref). That the curve reads this node is
// INFERRED: the export names no node for these rows. The desert's
// SAN_Wilderness_Pop_+5_linear rows stood at their base 10-15 under any
// Sunhaven, Azmaran or Aithanahr (#1837); every one of them is painted in the
// ZOI of the node its region is named for, or of a neighbour
// (SAN_Lawless_Region: Aithanahr, Sunhaven). AOC_DYNAMIC_LEVEL_BY_ZOI_OFF=1
// leaves them at their base, as before.
void GameServer::scale_population_level(aoc::world::NpcPlacement& placement) {
    if (placement.dynamic_node == 0 && placement.dynamic_by_zone &&
        !aoc::config::dev_settings::flag("AOC_DYNAMIC_LEVEL_BY_ZOI_OFF")) {
        if (war_zoi_nodes_.empty()) {
            const auto zois_path = config_.design_directory / "zois.json";
            if (std::filesystem::exists(zois_path)) war_zoi_nodes_ = aoc::wars::load_zoi_nodes(zois_path);
        }
        const auto zoi = creature_loot().zone_at(placement.x_cm, placement.y_cm, placement.z_cm).zoi_id;
        if (const auto it = war_zoi_nodes_.find(zoi); zoi && it != war_zoi_nodes_.end()) placement.dynamic_node = it->second;
    }
    if (placement.dynamic_node == 0 || !node_levels_.levels_loaded()) return;
    aoc::world::apply_dynamic_level(placement, dynamic_level_table(),
                                    node_levels_.level_if_loaded(placement.dynamic_node));
}

// Startup stands the population before node levels are settled, so the first
// health and the combat board are at the rolled level. Once the levels are
// final, recompute both. No player is connected yet, so resetting health is
// not healing a wound.
void GameServer::rescale_population_levels() {
    // The curves are read here, on the start thread, whether or not a node's
    // level is known yet: every later ask, wherever a row stands, only reads
    // the table (DesignLibrary::dynamic_levels).
    dynamic_level_table();
    if (!node_levels_.levels_loaded()) return;
    int changed = 0;
    for (auto& [actor, entry] : population_actors_) {
        auto& placement = entry.placement;
        if (placement.dynamic_node == 0 && !placement.dynamic_by_zone) continue;
        const int before = placement.level;
        scale_population_level(placement);
        if (placement.level == before) continue;
        if (stat_design_ && placement.monster_definition)
            placement.health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype, placement.level,
                                                      placement.elite_rank, &placement.monster_definition->weights,
                                                      placement.monster_definition->stat_scaling), placement.world_boss_tuned);
        if (auto* npc = npc_combat_.mutable_find(actor)) {
            npc->level = placement.level;
            npc->max_health = placement.health;
            npc->health = placement.health;
        }
        ++changed;
    }
    if (changed)
        spdlog::info("dynamic level: {} population actors took their node's curve offset", changed);
}

// An in-place respawn stands the same actor back up: a hunting carcass, a
// quest pawn, or any point while independent respawns are off. The successor
// path re-reads the curve (stand_population_successor); this is that read for
// the actor that does not get a successor. A node that ranked up since this
// actor last stood would otherwise reopen at the old offset. Hunting ravens
// are that path even when independent respawns are on. True when the level
// changed: a connection that has the actor open was shown the old level and
// offset, and the in-place respawn sends health and is_dead alone, so the
// caller drops the population views and the next tick opens it again.
bool GameServer::refresh_population_level(uint64_t actor) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return false;
    auto& placement = entry->second.placement;
    const int before = placement.level;
    scale_population_level(placement);
    if (placement.level == before) return false;
    if (stat_design_ && placement.monster_definition)
        placement.health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype, placement.level,
                                                  placement.elite_rank, &placement.monster_definition->weights,
                                                  placement.monster_definition->stat_scaling), placement.world_boss_tuned);
    if (auto* npc = npc_combat_.mutable_find(actor)) {
        npc->level = placement.level;
        npc->max_health = placement.health;
        // Not current health. The only caller stands a corpse up next, and
        // NpcCombat::respawn returns without clearing died_at, effects or
        // dead_ when the actor is already alive (health above 0). It sets
        // health from max_health itself.
    }
    return true;
}

// One placement made a population actor: its health off the design data, its NetGUID block, its GUIDs and its
// carcass ids, and its open built once to check the wire profile. Throws for a placement that cannot stand (health
// or an allocation failing): the load refuses the whole population for it, a dev API spawn only itself. Its block
// key is "npc:<id>"; the load gives it its point (`slot`), a dev API spawn has none.
GameServer::PopulationActor GameServer::mint_population_actor(aoc::world::NpcPlacement placement) {
    // A dynamic row's offset, when the owning node's level is already known.
    // At startup it is not (rescale_population_levels runs after the levels
    // settle); a later mint, a dev spawn, sees it.
    scale_population_level(placement);
    // The scaling list is the creature's own: a node guard is built
    // from an overtuned one, which is what makes it a guard.
    placement.health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype,
        placement.level, placement.elite_rank, &placement.monster_definition->weights,
        placement.monster_definition->stat_scaling), placement.world_boss_tuned);
    // A training dummy (`!spawn dummy`, stood here by `spawn_for_gm`) keeps its own health, whatever its archetype's is.
    if (placement.dummy) placement.health = aoc::world::kTrainingDummyHealth;
    if (placement.health <= 0) throw std::runtime_error(placement.id + ": health calculation failed");
    const auto allocation = allocate_player_block("npc:" + placement.id);
    if (!allocation.is_valid()) throw std::runtime_error(placement.id + ": NetGUID allocation failed");
    // A modular creature gets the appearance GUID minted too; a goblin, which
    // carries its mesh on its own Blueprint, does not need one.
    // A placement dressed as a character of its own (a starter NPC,
    // a quest pawn) is modular even where its class is not.
    auto guids = aoc::net::NpcEmitter::mint(allocation, 6, aoc::world::placement_has_appearance(placement));
    // `mint` reserves a UInteractableComponent GUID for every actor,
    // at actor+24 (kHuntingInteractableOffset; +22 is already
    // CollisionCylinder in this emitter's own layout). Reserved
    // unconditionally -- the emitter (`NpcEmitter::
    // build_monster_payload`) only WRITES the dynamic block for a
    // placement with an interaction of its own (the trader, vendor
    // and starter NPC stamps) or with this creature's own
    // carcass-interaction ids (below), so any other actor's
    // reserved-but-unused GUID never reaches the wire.
    // The two ids this creature's own IC payload gets patched with
    // (npc_emitter.cpp's own overwrite of the captured vendor
    // payload) -- looked up by exact archetype, only for the
    // "Hunting_" prefix the population data uses for a carcass
    // (docs/gathering-wire.md "Hunting carcass"). A lookup miss
    // leaves both zero, which is what keeps the IC off the wire for
    // that actor.
    stamp_hunting_ids(placement);
    if (placement.monster_definition && placement.ability_records.empty())
        placement.ability_records = monster_ability_records(*placement.monster_definition);
    // No channel here any more: one is taken per connection when the
    // monster is actually opened to it.
    // Validate the full wire profile before the server accepts
    // players. Any channel in the reserved range will do here; the one
    // it actually goes out on is chosen per connection. No viewer at
    // startup -- the two FastMap FGuids just stay the vendor
    // capture's own here, same as a real per-connection open would
    // with no parseable `char_id`.
    aoc::net::NpcEmitter::build_monster_open(placement, guids,
                                             aoc::net::kPopulationFirstChannel,
                                             /*current_health=*/std::nullopt,
                                             aoc::net::NpcEmitter::kFirstChannelSequence,
                                             /*viewer_character_guid=*/nullptr);
    auto block_key = "npc:" + placement.id;
    return PopulationActor{std::move(placement), std::move(guids), {}, std::move(block_key)};
}


// A minted actor on the combat board: its combatant, its zone and point of interest, its wire bindings.
void GameServer::register_population_actor(uint64_t actor, const PopulationActor& entry) {
    const auto& g = entry.guids;
    npc_combat_.add(entry.placement, actor);
    // Its ZOI and POI, from where it spawns (mob_loot.inl).
    settle_creature_zone(actor, entry.placement);
    npc_combat_.bind(actor, g.components[5].ObjectId, g.components[3].ObjectId,
        g.floating_text.ObjectId, g.collision_cylinder.ObjectId,
        g.actor.ServerId, g.actor.Randomizer, 0, g.components[4].ObjectId);
    auto* combatant = npc_combat_.mutable_find(actor);
    combatant->stat_array_key = 1;
    combatant->open_ability_records = entry.placement.ability_records;
    apply_npc_spawn_effects(actor);
}


/// A creature that stands where it is put, with no point of its own and no successor (a dev API creature, an item giver, a creature
/// a story quest's set stands): minted, kept in `population_actors_`, registered on the combat board and filed in the open pass's
/// grid at once (`population_grid_file`), so that none of them makes the next open pass build the whole grid again. Throws what
/// `mint_population_actor` throws; `retire_placed_creature` takes it off again.
const GameServer::PopulationActor& GameServer::stand_placed_creature(aoc::world::NpcPlacement placement) {
    auto made = mint_population_actor(std::move(placement));
    const auto actor = made.guids.actor.ObjectId;
    const auto& entry = population_actors_.emplace(actor, std::move(made)).first->second;
    sync_population_gated_index(actor, entry.placement.id);
    register_population_actor(actor, entry);
    population_grid_file(actor, true);
    index_patrol_route(actor, entry.placement);
    stand_attached_character(actor);
    return entry;
}


/// Stand the attached character a population actor's blueprint names (CyclopsShaman -> CyclopsShaman_TotemTree_C), at the owner's
/// position, as its own population actor: `AttachedCharacterService::stand` (net/npc/attached_character_service.h), which asks
/// this server through `AttachedCharacterRelay` for the owner's entry, the blueprint and the stand itself.
uint64_t GameServer::stand_attached_character(uint64_t owner) {
    return attached_characters_.stand(owner);
}


/// Close an attached character with its owner, or drop the link when the tree itself is the one being retired.
void GameServer::detach_attached_character(uint64_t actor, const char* why) {
    attached_characters_.detach(actor, why);
}


/// Once both are open to this connection, the owner's CharacterMesh0 export and the tree's AttachmentReplication go out:
/// `AttachedCharacterService::offer`, which sends through `send_carried_attachment`.
void GameServer::offer_carried_attachment(ClientState& cs, const std::string& client_key, uint64_t actor) {
    attached_characters_.offer(client_key, actor, cs.population_views, cs.population_attach_sent);
}


/// The owner's CharacterMesh0 export, then the tree's AttachmentReplication on the tree's channel.
/// INFERRED: seated_on unchanged (offsets 0, scale 1); the socket is the blueprint's. No capture shows the attach.
bool GameServer::send_carried_attachment(ClientState& cs, const std::string& client_key, uint64_t tree, uint64_t owner,
                                         const std::string& socket) {
    const auto owner_entry = population_actors_.find(owner);
    if (owner_entry == population_actors_.end()) return false;
    const auto channel = cs.population_channels.channel_of(tree);
    if (!channel) return false;
    const auto& parent = owner_entry->second.guids.actor;
    aoc::protocol::emit::FIntrepidNetworkGUID mesh{parent.ObjectId + aoc::net::NpcEmitter::kCharacterMeshOffset,
                                                  parent.ServerId, parent.Randomizer};
    auto exports = aoc::net::NpcEmitter::mount_mesh_export(mesh, parent);
    const aoc::protocol::emit::MountLinkCodec::Reference mesh_ref{mesh.ObjectId, mesh.ServerId, mesh.Randomizer};
    auto seat = aoc::protocol::emit::MountLinkCodec::seated_on(
        parent.ObjectId, parent.ServerId, parent.Randomizer, mesh_ref, socket);
    if (!(exports.bit_pos() != 0 &&
          send_reliable_blocks_with_exports(cs, cs.addr, client_key, channel, exports, exports.bit_pos()) &&
          send_reliable_blocks(cs, cs.addr, client_key, channel, seat))) {
        return false;
    }
    if (const auto* npc = npc_combat_.find(tree); npc && npc->combat_guid) {
        const auto targetable = aoc::protocol::emit::CombatInfoCodec::creature_targetability(
            npc->combat_guid, npc->server_id, npc->randomizer, !npc->alive(), true, true);
        send_reliable_blocks(cs, cs.addr, client_key, channel, targetable);
    }
    send_npc_nameplate(cs, client_key, tree, true);
    return true;
}

void GameServer::send_npc_nameplate(ClientState& cs, const std::string& client_key, uint64_t actor, bool hide) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return;
    const auto channel = cs.population_channels.channel_of(actor);
    if (!channel) return;
    const auto block = aoc::protocol::emit::CharacterInfoCodec::block(
        entry->second.guids.components[2],
        aoc::protocol::emit::CharacterInfoCodec::hide_nameplate_and_targeted(hide));
    send_reliable_blocks(cs, cs.addr, client_key, channel, block);
}


// ---- The attached characters' component (net/npc/attached_character_service.h) ----

const aoc::world::NpcPlacement* GameServer::AttachedCharacterRelay::placement(uint64_t actor) const {
    const auto entry = server.population_actors_.find(actor);
    if (entry == server.population_actors_.end() || !server.stat_design_) return nullptr;
    return &entry->second.placement;
}

std::shared_ptr<const aoc::world::MonsterDefinition> GameServer::AttachedCharacterRelay::blueprint(
    const std::string& class_name) {
    return server.monster_spawns_.catalog(server.config_.monster_blueprints).find(class_name);
}

aoc::net::StoodAttachedCharacter GameServer::AttachedCharacterRelay::stand(aoc::world::NpcPlacement placement) {
    const auto& stood = server.stand_placed_creature(std::move(placement));
    return aoc::net::StoodAttachedCharacter{stood.guids.actor.ObjectId, stood.placement.archetype};
}

void GameServer::AttachedCharacterRelay::retire(uint64_t tree, const char* why) {
    server.retire_population_corpse(tree, why);
}

bool GameServer::AttachedCharacterRelay::gate_closed(uint64_t actor) const {
    return server.population_gate_closed_.count(actor) > 0;
}

void GameServer::AttachedCharacterRelay::close_gate(uint64_t actor) {
    server.population_gate_closed_.insert(actor);
}

void GameServer::AttachedCharacterRelay::open_gate(uint64_t actor) {
    server.population_gate_closed_.erase(actor);
}

void GameServer::AttachedCharacterRelay::set_gated(uint64_t actor, bool gated) {
    server.npc_combat_.set_gated(actor, gated);
}

void GameServer::AttachedCharacterRelay::let_go_everywhere(uint64_t actor) {
    for (auto& [key, cs] : server.clients_) server.let_go_of_population_view(cs, key, actor);
}

bool GameServer::AttachedCharacterRelay::alive(uint64_t actor) const {
    const auto* combatant = server.npc_combat_.find(actor);
    return combatant && combatant->alive();
}

bool GameServer::AttachedCharacterRelay::hates_viewer(uint64_t actor, const std::string& client_key) const {
    return server.population_hates_viewer(actor, client_key);
}

std::string GameServer::AttachedCharacterRelay::attachment_socket(uint64_t owner) const {
    const auto entry = server.population_actors_.find(owner);
    if (entry == server.population_actors_.end()) return std::string();
    const auto* def = entry->second.placement.monster_definition.get();
    if (!def) return std::string();
    return def->attached_character_socket;
}

bool GameServer::AttachedCharacterRelay::send_attachment(const std::string& client_key, uint64_t tree, uint64_t owner,
                                                         const std::string& socket) {
    auto* connection = server.clients_.find(client_key);
    if (!connection) return false;
    return server.send_carried_attachment(*connection, client_key, tree, owner, socket);
}

std::array<double, 3> GameServer::AttachedCharacterRelay::move_attached(
    uint64_t tree, double x, double y, double z, double yaw) {
    double gx = x, gy = y, gz = z;
    if (auto entry = server.population_actors_.find(tree); entry != server.population_actors_.end()) {
        // Convert caller's center Z (owner's standing height above floor) to floor Z and ground the tree using its own
        // standing height (`standing_height_of`, 600 cm for TotemTree vs 500 cm for CyclopsShaman).
        const auto& tree_def = entry->second.placement.monster_definition;
        const double tree_standing = aoc::world::standing_height_of(tree_def);
        double ref_standing = tree_standing;
        if (const auto owner = server.attached_characters_.owner_of_attached(tree)) {
            if (const auto* owner_npc = server.npc_combat_.find(*owner)) {
                ref_standing = aoc::world::standing_height_of(owner_npc->monster_definition);
            }
        }
        const double approx_floor = z - ref_standing;
        if (const auto floor = server.nav_floor_under(x, y, approx_floor + tree_standing, tree_standing)) {
            gz = *floor + tree_standing;
        } else if (const auto land = server.visible_landscape(x, y);
                   land && std::abs(*land - approx_floor) <= 300.0) {
            gz = *land + tree_standing;
        } else {
            gz = approx_floor + tree_standing;
        }
        // Invalidate cached initial spawn ground so `home_of()` / `ground_unopened()` never snaps the planted tree
        // back to Tumok's original spawn point.
        server.spawn_ground_.erase(entry->second.placement.id);
        server.population_grid_file(tree, false);
        entry->second.placement.x_cm = gx;
        entry->second.placement.y_cm = gy;
        entry->second.placement.z_cm = gz;
        entry->second.placement.yaw_deg = yaw;
        server.population_grid_file(tree, true);
    }
    if (auto* combatant = server.npc_combat_.mutable_find(tree)) {
        combatant->x = gx;
        combatant->y = gy;
        combatant->z = gz;
        server.npc_combat_.moved(tree);
        server.npc_facing_[tree] = yaw;
    }
    return {gx, gy, gz};
}

void GameServer::AttachedCharacterRelay::set_targetability(uint64_t tree, bool invulnerable, bool not_targetable) {
    // A carried totem tree starts permanently `untouchable` in its definition copy; planting clears that
    // while pickup restores it, alongside dynamic `invulnerable` and `not_targetable`.
    const bool hide = invulnerable && not_targetable;
    if (auto* combatant = server.npc_combat_.mutable_find(tree)) {
        combatant->untouchable = hide;
    }
    server.set_npc_targetability(tree, invulnerable, not_targetable);
    for (auto& [key, cs] : server.clients_) {
        if (cs.phase < ClientState::CONNECTED) continue;
        server.send_npc_nameplate(cs, key, tree, hide);
    }
}

void GameServer::AttachedCharacterRelay::broadcast_detached(uint64_t tree, double x, double y, double z, double yaw) {
    const auto block = aoc::protocol::emit::MountLinkCodec::npc_detached(x, y, z, yaw, server.synchronized_seconds());
    for (auto& [key, cs] : server.clients_) {
        const auto channel = cs.population_channels.channel_of(tree);
        if (!channel) {
            cs.population_attach_sent.erase(tree);
            continue;
        }
        // Mark watchers that received the detach block as synchronized so the 100 ms population pass does not re-emit
        // a duplicate `send_planted`.
        if (server.send_reliable_blocks(cs, cs.addr, key, channel, block)) {
            cs.population_attach_sent.insert(tree);
        } else {
            cs.population_attach_sent.erase(tree);
        }
    }
}

void GameServer::AttachedCharacterRelay::broadcast_reattached(uint64_t tree, uint64_t owner, const std::string& socket) {
    for (auto& [key, cs] : server.clients_) {
        if (!cs.population_channels.channel_of(owner) || !cs.population_channels.channel_of(tree)) {
            cs.population_attach_sent.erase(tree);
            continue;
        }
        if (server.send_carried_attachment(cs, key, tree, owner, socket)) {
            cs.population_attach_sent.insert(tree);
        } else {
            cs.population_attach_sent.erase(tree);
        }
    }
}

bool GameServer::AttachedCharacterRelay::send_planted(const std::string& client_key, uint64_t tree, double x, double y,
                                                      double z, double yaw) {
    auto* cs = server.clients_.find(client_key);
    if (!cs) return false;
    const auto channel = cs->population_channels.channel_of(tree);
    if (!channel) return false;
    const auto detach = aoc::protocol::emit::MountLinkCodec::npc_detached(x, y, z, yaw, server.synchronized_seconds());
    if (!server.send_reliable_blocks(*cs, cs->addr, client_key, channel, detach)) return false;
    if (const auto* npc = server.npc_combat_.find(tree); npc && npc->combat_guid) {
        const auto targetable = aoc::protocol::emit::CombatInfoCodec::creature_targetability(
            npc->combat_guid, npc->server_id, npc->randomizer, !npc->alive(), npc->invulnerable, npc->not_targetable);
        server.send_reliable_blocks(*cs, cs->addr, client_key, channel, targetable);
    }
    server.send_npc_nameplate(*cs, client_key, tree, false);
    return true;
}

void GameServer::notify_tumok_tree_died(uint64_t owner_actor, std::chrono::steady_clock::time_point now) {
    auto* owner = npc_combat_.mutable_find(owner_actor);
    if (!owner || !owner->alive() || !npc_aggro_.find(owner_actor)) return;
    const auto* plan = npc_plan(*owner);
    if (!plan) return;
    std::optional<size_t> enrage_phase;
    for (size_t i = 0; i < plan->phases.size(); ++i) {
        if (plan->phases[i].name == "EnragePhase") {
            enrage_phase = i;
            break;
        }
    }
    if (!enrage_phase) return;
    auto& fight = npc_aggro_.fight(owner_actor);
    if (fight.phase == enrage_phase) return;
    fight.phase = *enrage_phase;
    fight.phase_began = now;
    fight.fixate_target.clear();
    if (tumok_mushrooms_) tumok_mushrooms_->on_tree_phase_ended(owner_actor);
    // Apply Tumok's retail Enraged buff (`CyclopsShaman_Enraged_Buff`, 0x63344d835684) immediately when his
    // planted totem tree is destroyed so EnragePhase and damage scaling match killing the tree early.
    if (const auto* buff = effect_records().find_by_id(0x63344d835684ULL)) {
        hold_npc_self_effect(owner_actor, {buff->id, buff->name, 1, false}, "planted totem tree died");
    }
    spdlog::info("[Combat] {}'s planted Totem Tree fell: entering EnragePhase", owner->id);
}


bool GameServer::initialize_monster_population() {
    if (!config_.monster_population_enabled || population_initialized_) return true;
    try {
        if (!config_.native_mode || is_relay_mode()) {
            // A native-world default must not change replay/relay startup.
            if (config_.monster_population.empty()) return true;
            throw std::runtime_error("monster population requires native emulation mode");
        }
        const auto population_path = config_.monster_population.empty()
            ? aoc::util::resolve_runtime_directory("config/monsters/populations") / "world.json"
            : std::filesystem::path(config_.monster_population);
        const auto& catalog = monster_spawns_.catalog(config_.monster_blueprints);
        // The starting areas' people whose slots world.json halved stand
        // every time (design/starter-npcs.json whole_slots; off with
        // config/story-quests.json whole_starter_slots). Only for the bundled
        // world.
        const auto whole = config_.monster_population.empty() && story_settings().whole_starter_slots
            ? starter_npc_catalog().whole_slots() : std::set<std::string>{};
        auto candidate = aoc::world::MonsterPopulation::load(population_path, catalog, whole);
        if (!whole.empty())
            spdlog::info("[Population] {} of the starting areas' {} slots that stand part of the time made whole "
                         "(design/starter-npcs.json whole_slots): the Lionguards, Hammerhands, Shoreguards and "
                         "travellers there stand every time", candidate.slots_made_whole, whole.size());
        // The traders and the scenery beside them (docs/trading.md section
        // 2), from a file of their own: world.json is written whole by
        // tools/import_population.py, and rows put into it by hand would go
        // with the next import. Only beside the bundled world -- a population
        // named on the command line is a test of its own and gets nothing it
        // did not ask for.
        if (config_.monster_population.empty()) {
            // Index ordinary wilderness world.json mobs overlapping buildable freehold fences (#1908 + #1924).
            // Unclaimed plots keep their mobs; only claimed freeholds hold their overlapping wilderness slots out of
            // the world via the population gate system (`freehold_mob_clearance_`). Indexed before merging world bosses,
            // traders, vendors, starters, quest pawns, harbours, and node layouts so those are never touched.
            if (const uint32_t margin_cm = aoc::config::dev_settings::uint("AOC_FREEHOLD_MOB_EXCLUSION_CM"); margin_cm > 0) {
                const auto& estates = catalogs_.freehold_estates(config_.design_directory);
                const auto summary = freehold_mob_clearance_.index_wilderness(
                    candidate, estates, static_cast<double>(margin_cm));
                spdlog::info("[Population] Freehold clearance ({} cm around claimed fences): {} wilderness slot(s) "
                             "indexed across {} buildable estate(s); unclaimed plots keep their mobs",
                             margin_cm, summary.indexed_slots, summary.estates_with_overlaps);
            }
            // The world bosses that stand on their own (Tumok the Wretched;
            // docs/monster-population.md "World bosses").
            const auto bosses_path =
                aoc::util::resolve_config_file("monsters/populations/world-bosses.json");
            if (std::filesystem::exists(bosses_path)) {
                try {
                    auto bosses = aoc::world::MonsterPopulation::load(bosses_path, catalog);
                    // A row world.json places already (a re-import that reads the Bloodmage Triune's class,
                    // docs/monster-population.md) stays world.json's; the file's other rows still join.
                    const auto taken = candidate.take_out_clashes(bosses);
                    if (!taken.empty()) {
                        std::string ids;
                        for (const auto& id : taken) ids += (ids.empty() ? "" : ", ") + id;
                        spdlog::warn("[Population] {} row(s) of {} are placed by world.json already, which stands: {}; "
                                     "take them out of the file", taken.size(), bosses_path.string(), ids);
                    }
                    const auto added = bosses.placements.size();
                    bosses.mark_world_bosses();   // only this file's `boss` rows: world.json's giants are not world bosses
                    candidate.merge(std::move(bosses));
                    spdlog::info("[Population] {} world boss(es) from {} join the world", added, bosses_path.string());
                } catch (const std::exception& error) {
                    spdlog::error("[Population] could not merge world bosses from {} ({}); they are not placed",
                                  bosses_path.string(), error.what());
                }
            } else {
                spdlog::warn("[Population] No {}; Tumok the Wretched is not placed", bosses_path.string());
            }
            const auto trading_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "trading.json";
            if (std::filesystem::exists(trading_path)) {
                auto trading = aoc::world::MonsterPopulation::load(trading_path, catalog);
                const auto added = trading.placements.size();
                candidate.merge(std::move(trading));
                spdlog::info("[Population] {} placements from {} join the world", added, trading_path.string());
            } else {
                spdlog::warn("[Population] No {}; the traders at Aven's End, Briarmoor, Bonfire and Hammerrest "
                             "are not placed", trading_path.string());
            }
            // The reagent and equipment vendors of the six starting areas
            // (docs/trading.md "Vendors"), written by make_vendors.py.
            const auto vendors_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "vendors.json";
            if (std::filesystem::exists(vendors_path)) {
                auto vendors = aoc::world::MonsterPopulation::load(vendors_path, catalog);
                const auto added = vendors.placements.size();
                candidate.merge(std::move(vendors));
                spdlog::info("[Population] {} placements from {} join the world", added, vendors_path.string());
            } else {
                spdlog::warn("[Population] No {}; the reagent and equipment vendors of the starting areas are not "
                             "placed", vendors_path.string());
            }
            // The starting areas' characters world.json does not stand
            // (docs/starter-quests.md), written by
            // design generator.
            const auto starter_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "starter-npcs.json";
            if (std::filesystem::exists(starter_path)) {
                auto starter = aoc::world::MonsterPopulation::load(starter_path, catalog);
                const auto added = starter.placements.size();
                candidate.merge(std::move(starter));
                spdlog::info("[Population] {} placements from {} join the world", added, starter_path.string());
            } else {
                spdlog::warn("[Population] No {}; the starting areas' missing quest givers, villagers and sentries "
                             "are not placed", starter_path.string());
            }
            // The characters the quests are done at -- 1037's injured
            // travellers -- and the creature a Kill objective needs that
            // retail's data places nowhere -- The Dig's Overseer --
            // written by design generator
            // (quest_objects.inl `stamp_quest_pawn` dresses the travellers;
            // the Overseer is a hostile row of his own class, no pawn).
            const auto pawns_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "quest-pawns.json";
            if (std::filesystem::exists(pawns_path)) {
                auto pawns = aoc::world::MonsterPopulation::load(pawns_path, catalog);
                const auto added = pawns.placements.size();
                candidate.merge(std::move(pawns));
                spdlog::info("[Population] {} placements from {} join the world", added, pawns_path.string());
            } else {
                spdlog::warn("[Population] No {}; the injured travellers of Hands of the Just and The Dig's Overseer "
                             "are not placed", pawns_path.string());
            }
            // The ten harbours' service NPCs (docs/harbours.md), written by
            // design generator.
            const auto harbours_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "harbours.json";
            if (std::filesystem::exists(harbours_path)) {
                auto harbours = aoc::world::MonsterPopulation::load(harbours_path, catalog);
                const auto added = harbours.placements.size();
                candidate.merge(std::move(harbours));
                spdlog::info("[Population] {} placements from {} join the world", added, harbours_path.string());
            } else {
                spdlog::warn("[Population] No {}; the harbours stand empty", harbours_path.string());
            }
            // The node layouts' own population (docs/monster-population.md, "Node layouts' own population"): the
            // guards and townsfolk of each settlement level and the creature rings round each node that its
            // layout's population sets place (FLayoutRecord PopulationSetsIds), written by
            // design generator, each under the node-level gate of
            // design/node-layout-gates.json. Without those gates every level's townsfolk would stand at once, so
            // the population is not stood without them. AOC_NODE_LAYOUT_POPULATION_OFF=1 stands none of it, as
            // before. The rules are world/node_layout_population.h's (test_monster_population).
            const auto layouts_path =
                aoc::util::resolve_runtime_directory("config/monsters/populations") / "node-layouts.json";
            const auto layout_gates_path = config_.design_directory / "node-layout-gates.json";
            using LayoutOutcome = aoc::world::NodeLayoutPopulation::Outcome;
            auto layouts = aoc::world::NodeLayoutPopulation::load(layouts_path, layout_gates_path,
                                                                  config_.design_directory / "zois.json", catalog,
                                                                  node_layout_population_enabled());
            switch (layouts.outcome) {
            case LayoutOutcome::Off:
                spdlog::info("[Population] AOC_NODE_LAYOUT_POPULATION_OFF: {} is not placed; the node towns stand "
                             "without their guards and townsfolk and no creature ring stands round them",
                             layouts_path.string());
                break;
            case LayoutOutcome::NoFile:
                spdlog::warn("[Population] No {}; the node towns stand without their guards and townsfolk and no "
                             "creature ring stands round them", layouts_path.string());
                break;
            case LayoutOutcome::NoGates:
                spdlog::warn("[Population] No node-level gates read from {}; {} is not placed, since every "
                             "settlement level's guards and townsfolk would stand at once",
                             layout_gates_path.string(), layouts_path.string());
                break;
            case LayoutOutcome::Stood: {
                const auto wildlife_gated = aoc::world::SettlementWildlifeGate::apply(layouts.population, layouts.gates);
                const auto added = layouts.population.placements.size();
                candidate.merge(std::move(layouts.population));
                node_layout_gates_ = std::move(layouts.gates);
                spdlog::info("[Population] {} placements from {} join the world: the node layouts' guards, "
                             "townsfolk and creature rings; {} of its rows under a node-level gate ({})", added,
                             layouts_path.string(), node_layout_gates_.gated(), layout_gates_path.string());
                if (wildlife_gated.gated_rows)
                    spdlog::info("[Population] Settlement wildlife overlap gate: {} layout rows across {} settlement(s) "
                                 "capped below town citizen level", wildlife_gated.gated_rows,
                                 wildlife_gated.regions_affected);
                break;
            }
            }
        }
        // Which way each creature faces, and the level range its population
        // set gives it (design/population-placements.json,
        // world/population_placements.h, docs/monster-population.md):
        // world.json stands every creature facing yaw 0, where retail faces
        // it set yaw + in-set yaw. The range is kept for the aggro level
        // curve only, and the spawn's own AggroRadius for the notice. Positions
        // are not moved. Before the opens are built below, so the first open
        // already faces the right way.
        aoc::world::PopulationHuntingMix::Result hunting_mix;
        {
            const auto placements_path = config_.design_directory / "population-placements.json";
            const auto placements = aoc::world::PopulationPlacements::load(placements_path);
            if (placements.empty()) {
                spdlog::warn("[Population] No placements read from {} ({}): every creature faces the yaw its "
                             "population file gives it, 0 for world.json, notices at its class's AggroRadius and "
                             "carries no rare-spawn tag", placements_path.string(), placements.problem());
            } else {
                if (!placements.problem().empty())
                    spdlog::warn("[Population] {} was not read whole: {}", placements_path.string(),
                                 placements.problem());
                const auto applied = placements.apply(candidate);
                spdlog::info("[Population] Facing from {}: {} as their set and in-set entry face, {} seeded from "
                             "their spawn slot (area points, random-rotation entries), {} unmatched stay at their "
                             "yaw, {} the file does not name keep theirs; {} carry their set's level range for "
                             "the aggro curve", placements_path.string(), applied.composed, applied.seeded,
                             applied.unmatched, applied.not_named, applied.set_levels);
                // The spawns' own aggro radii (docs/creature-ai.md, "Notice"):
                // most of the starting areas' creatures notice nobody by
                // proximity in retail, their spawn's AggroRadius being 0.
                // How many of the zeros the switches ignore (notice.ignore_zero_spawn_override for every spawn,
                // notice.ignore_zero_override_regions for the listed regions'): those notice at their class's.
                const auto& notice = creature_ai().notice;
                size_t zero_ignored = 0;
                if (notice.spawn_override)
                    for (const auto& placed : candidate.placements)
                        if (placed.aggro_radius_override_cm && *placed.aggro_radius_override_cm <= 0.0 &&
                            aoc::world::ignores_zero_spawn_override(notice.ignore_zero_spawn_override,
                                                                    notice.ignore_zero_override_regions, placed.region))
                            ++zero_ignored;
                spdlog::info("[Population] Aggro radius from {}: {} of {} placed creatures carry their spawn's own "
                             "({} of them 0, {} of those ignored by notice.ignore_zero_spawn_override or "
                             "notice.ignore_zero_override_regions and noticing at their class's, the rest noticing "
                             "nobody until hit; {} their population asset's), of {} "
                             "instance and {} asset overrides; notice.spawn_override {}",
                             placements_path.string(), applied.aggro_overrides, candidate.placements.size(),
                             applied.aggro_zero, zero_ignored, applied.aggro_from_asset, placements.aggro_instances(),
                             placements.aggro_assets(),
                             creature_ai().notice.spawn_override ? "ON: they notice at it"
                                                                 : "OFF: every creature notices at its class's");
                const auto& leash_cfg = creature_ai().leash;
                size_t leash_below_min = 0;
                if (leash_cfg.spawn_override && leash_cfg.min_spawn_override_cm > 0.0)
                    for (const auto& placed : candidate.placements)
                        if (placed.leash_radius_override_cm &&
                            !aoc::world::resolve_spawn_leash_radius_cm(placed.leash_radius_override_cm,
                                                                       leash_cfg.spawn_override,
                                                                       leash_cfg.min_spawn_override_cm))
                            ++leash_below_min;
                spdlog::info("[Population] Leash radius from {}: {} of {} placed creatures carry their asset's own "
                             "override ({} ignored below leash.min_spawn_override_cm {:.0f} cm, falling back to "
                             "class), of {} asset overrides; leash.spawn_override {}",
                             placements_path.string(), applied.leash_overrides, candidate.placements.size(),
                             leash_below_min, leash_cfg.min_spawn_override_cm, placements.leash_assets(),
                             leash_cfg.spawn_override ? "ON" : "OFF");
                // The rare-spawn tag its spawn records give a creature
                // (docs/monster-population.md, "The rare-spawn tag"): marked
                // here, read by the kill rewards.
                spdlog::info("[Population] Rare-spawn tag from {}: {} of {} placed creatures carry it, of {} asset, "
                             "{} instance and {} (instance, asset) records", placements_path.string(),
                             applied.rare_spawns, candidate.placements.size(), placements.rare_assets(),
                             placements.rare_instances(), placements.rare_pairs());
            }
            // Every point of a species with a huntable variant draws between the two, at the share retail's own
            // two-way slots give the pair (config/gathering-tuning.json hunting_mix, world/population_hunting_mix.h).
            // After the facing, so the new alternative faces as its point does; its own asset's aggro, leash and
            // rare tag from `placements`. Its gate is its source's, given once the gates are read (below).
            if (config_.monster_population.empty() && gathering_tuning().hunting_mix.enabled) {
                const auto mix = aoc::world::PopulationHuntingMix::learn(candidate);
                hunting_mix = mix.apply(candidate, population_random_,
                                        aoc::live_rates::factor(aoc::live_rates::Rate::HuntShare),
                                        [&](aoc::world::NpcPlacement& placement) { placements.apply(placement); });
                spdlog::info("[Population] Hunting mix: {} points that stood one class only now draw between the "
                             "ordinary and the huntable one at retail's share ({} class pairs learned); {} of them "
                             "stand the huntable one now", hunting_mix.slots_mixed, hunting_mix.pairs,
                             hunting_mix.now_huntable);
            }
        }
        // How much of each region stands (config/population-density.json, world/population_density.h): our tuning for the
        // places testers found far busier than retail. After the rare-spawn tags, which it never thins.
        {
            const auto density_path = aoc::util::resolve_config_file("population-density.json");
            const auto density = aoc::world::PopulationDensity::load(density_path);
            if (!density.problem.empty()) {
                spdlog::warn("[Population] {} {}: every region stands whole", density_path.string(), density.problem);
            } else {
                const auto thinned = aoc::world::thin_population(candidate, density);
                for (const auto& [region, counts] : thinned.by_region)
                    spdlog::debug("[Population] {} at density {:.2f}: {} of {} slots stand", region, density.of(region),
                                 counts.first, counts.first + counts.second);
                spdlog::info("[Population] Density from {}: {} slots stand, {} left empty; {} curve(s) by node level judge "
                             "the rest with the gates", density_path.string(), thinned.kept, thinned.removed,
                             density.level_curves.size());
                population_density_ = density;
            }
        }
        apply_population_platform_ground(candidate);   // onto the node towns' own landscape, once the files have joined
        apply_population_cave_ground(candidate);       // onto a cave's own floor, the Ursine Caves'
        // The alignments each spawn adds ahead of its class's (`apply_spawn_alignments`), before the opens are built.
        apply_spawn_alignments(candidate, "the world population");
        apply_population_exact_location(candidate);
        apply_settlement_layout_npc_ground(candidate);
        // Exclude non-aquatic Land spawns deeply submerged beneath a WaterPPV_C swim/sea surface (#1855).
        if (creature_ai().collision.exclude_submerged_cm > 0.0) {
            if (const auto* water = water_volumes(); water && !water->empty()) {
                const auto filtered = aoc::world::filter_submerged_population(
                    candidate, *water, terrain().empty() ? nullptr : &terrain(), &node_platforms(),
                    &catalogs_.population_snapping(config_.design_directory),
                    creature_ai().collision.exclude_submerged_cm);
                if (filtered.removed)
                    spdlog::info("[Population] Submerged filter (>{:.0f} cm): {} slots removed across {} regions, "
                                 "{} kept", creature_ai().collision.exclude_submerged_cm, filtered.removed,
                                 filtered.by_region.size(), filtered.kept);
            }
        }
        // No two points on one floor closer than respawn.spacing_cm (docs/monster-population.md, "Spacing"), once
        // every file has joined and stands on its ground; each respawn stands on its point, so this is the only pass.
        if (creature_ai().collision.enabled) {
            const auto spaced = aoc::world::space_population(candidate, creature_ai().respawn.spacing_cm,
                [&](const aoc::world::NpcPlacement& at) -> std::optional<std::array<double, 3>> {
                    const auto stands = place_population_spawn(at);
                    using Why = aoc::world::SpawnGround::Why;
                    if (!stands.known || (stands.why != Why::OnFloor && stands.why != Why::Moved)) return std::nullopt;
                    return std::array{stands.x, stands.y, stands.z};
                });
            spdlog::info("[Population] Spacing {:.0f} cm: {} points stood closer to another, {} moved onto a ring round "
                         "their own, {} kept (no clear spot on their floor)", creature_ai().respawn.spacing_cm,
                         spaced.crowded, spaced.moved, spaced.kept);
        }
        // How many of them their StateTree's own combat plan covers
        // (design/creature-ai-records.json, docs/creature-ai.md). Read and
        // counted here; nothing acts on a plan yet.
        if (const auto& records = creature_ai_records(); !records.empty()) {
            size_t planned = 0;
            std::set<std::string> legacy;
            for (const auto& placement : candidate.placements) {
                if (!placement.monster_definition) continue;
                if (records.plan_for(placement.monster_definition->inheritance)) ++planned;
                else legacy.insert(placement.archetype);
            }
            spdlog::info("[Combat] {} of {} placed creatures have a StateTree combat plan; {} classes have none "
                         "and keep the legacy rotation, chase and leash", planned, candidate.placements.size(),
                         legacy.size());
        }
        ensure_stat_design();
        if (!stat_design_) throw std::runtime_error("missing stat design data");
        // Compute every entry before publishing any combatant. No partial world.
        std::map<uint64_t, PopulationActor> actors;
        std::map<uint64_t, TraderSite> traders;
        std::map<uint64_t, VendorSite> vendors;
        std::map<uint64_t, StarterNpcSite> starters;
        std::set<std::string> points;   // the points taken so far (PopulationActor::slot)
        std::map<uint64_t, HarbourNpcSite> harbours;
        // The points that died before a restart and are not due yet
        // (world.population_respawns, docs/monster-population.md "Long
        // respawns"): they wait, nothing stands on them at load.
        std::map<std::string, aoc::storage::pg::PopulationRespawnRecord> kept_respawns;
        std::map<std::string, std::pair<aoc::world::NpcPlacement, aoc::storage::pg::PopulationRespawnRecord>>
            waiting_points;
        if (creature_ai().respawn.independent_of_corpse) {
            try {
                for (auto& record : population_respawn_store_.load()) kept_respawns[record.slot] = std::move(record);
            } catch (const std::exception& error) {
                spdlog::error("[Population] Could not read the kept respawns ({}); every point stands at load",
                              error.what());
            }
        }
        starter_npcs_stamped_ = 0;
        for (auto& placement : candidate.placements) {
            // A trader opens with its InteractableComponent (trading.inl),
            // and so does a vendor (vendors.inl); stamped before the open
            // below is validated, so the startup build is their own shape.
            const bool trader = stamp_trader(placement);
            const bool vendor = !trader && stamp_vendor(placement);
            // A starting-area character: its name, look and facing, and its
            // dialogue behind F (starter_npcs.inl).
            // A harbour's Harbor Master, Caravan Master or warehouse staff
            // (docs/harbours.md, harbours.inl).
            const bool harbour = !trader && !vendor && stamp_harbour_npc(placement);
            const auto* starter = trader || vendor || harbour ? nullptr : stamp_starter_npc(placement);
            if (starter) ++starter_npcs_stamped_;
            // A trader, vendor or harbour NPC the catalog also lists keeps its own interaction and idles as the
            // catalog says (starter_npcs.inl).
            if (trader || vendor || harbour) stamp_starter_idle(placement);
            // A quest's character (an injured traveller): its name, look and
            // the ICD F on it uses (quest_objects.inl).
            if (!trader && !vendor && !starter && !harbour) stamp_quest_pawn(placement);
            // What none of the stamps dressed -- a villager, guard or bandit of the world's population, a trader or a vendor
            // -- takes a face of the pool of its class, by the spot it stands on (world/npc_face.h), so the creatures of one
            // kind do not share one. The GUIDs its open reserves do not depend on it.
            aoc::world::dress_npc_face(placement, npc_outfits());
            // Its point: the population's own slot, or its id where the slot
            // is empty (a roster-shaped file) or a merged file named one
            // already taken.
            auto point = placement.spawn_slot;
            if (point.empty() || !points.insert(point).second) {
                point = "id:" + placement.id;
                points.insert(point);
            }
            // Dead before the restart and not due yet: it waits, minted when
            // its successor stands (stand_population_successor). A trader,
            // vendor, starter or harbour NPC never has a kept respawn.
            if (const auto kept = kept_respawns.find(point); kept != kept_respawns.end()) {
                const double now_s = std::chrono::duration<double>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                if (!trader && !vendor && !starter && !harbour && kept->second.respawn_at_epoch_s > now_s) {
                    // Made whole as mint_population_actor makes it (its health,
                    // its carcass ids), so a successor of the same class
                    // stands up whole from it.
                    if (stat_design_ && placement.monster_definition) {
                        scale_population_level(placement);
                        placement.health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype,
                            placement.level, placement.elite_rank, &placement.monster_definition->weights,
                            placement.monster_definition->stat_scaling), placement.world_boss_tuned);
                    }
                    if (placement.health > 0) {
                        stamp_hunting_ids(placement);
                        if (placement.monster_definition && placement.ability_records.empty())
                            placement.ability_records = monster_ability_records(*placement.monster_definition);
                        waiting_points.emplace(point, std::make_pair(placement, kept->second));
                        continue;
                    }
                }
            }
            auto made = mint_population_actor(placement);
            const auto& guids = made.guids;
            if (trader)
                traders.emplace(guids.interactable.ObjectId,
                    TraderSite{trade_catalog().outpost_for_trader(made.placement.id)->key, made.placement.id,
                               guids.actor, guids.interactable});
            if (vendor)
                vendors.emplace(guids.interactable.ObjectId,
                                VendorSite{made.placement.id, guids.actor, guids.interactable});
            if (starter && made.placement.interactable)
                starters.emplace(guids.interactable.ObjectId,
                                 StarterNpcSite{starter->key, guids.actor, guids.interactable});
            if (harbour)
                harbours.emplace(guids.interactable.ObjectId,
                                 HarbourNpcSite{made.placement.id, guids.actor, guids.interactable});
            made.slot = std::move(point);
            const auto actor = guids.actor.ObjectId;
            actors.emplace(actor, std::move(made));
        }
        for (const auto& [actor, entry] : actors) {
            register_population_actor(actor, entry);
            // Info, not debug. This is not a trace of what the server is
            // doing: it is the manifest of what the world stood up, written
            // once per start, and the only record of it anywhere. The file
            // holds every candidate; the seed picks one per slot at load, and
            // which one it picked exists here and nowhere else -- which is why
            // tools/population_panel.py and tools/verify_population_cycle.py
            // both read it.
            //
            // It was debug until 2026-09-19, and making info the default log
            // level therefore emptied the live map without a word: the page
            // answered, and had nothing to draw. The per-connection open and
            // unload lines and the player track stay at debug, because those
            // are the volume -- 45754 lines once is 8 MB, and those are 1.3 GB
            // an hour.
            spdlog::info("[Population] {} actor={:#x} class={} level={} HP={} position=({},{},{}) region={}",
                entry.placement.id, actor, entry.placement.archetype, entry.placement.level,
                entry.placement.health, entry.placement.x_cm, entry.placement.y_cm, entry.placement.z_cm,
                entry.placement.region.empty() ? "-" : entry.placement.region);
        }
        population_actors_ = std::move(actors);
        patrol_routes_.clear();
        active_patrol_routes_.clear();
        if (creature_ai().ambient_walk.enabled) {
            for (const auto& [actor, entry] : population_actors_) index_patrol_route(actor, entry.placement);
            spdlog::info("[Movement] Patrol route index: {} patrolling spawns indexed", patrol_routes_.size());
        }
        {
            std::vector<uint64_t> owners;
            owners.reserve(population_actors_.size());
            for (const auto& [actor, _] : population_actors_) owners.push_back(actor);
            for (const auto owner : owners) stand_attached_character(owner);
        }
        // Each point and what stands on it, for a respawn that is a new
        // actor (round 2, stage 4). Off, the actor stands back up in place
        // and nothing reads the points.
        if (creature_ai().respawn.independent_of_corpse) {
            for (const auto& [actor, entry] : population_actors_) population_slots_.add(entry.slot, actor);
            // The points that died before the restart wait out the rest of
            // their respawn; the successor stands from the parked placement
            // (stand_population_successor), drawn again like any respawn.
            const auto clocks = aoc::world::RespawnClocks::now();
            for (auto& [point, waiting] : waiting_points) {
                auto& [placement, record] = waiting;
                if (!population_slots_.add_waiting(point, clocks.steady_of(record.died_at_epoch_s),
                                                   clocks.steady_of(record.respawn_at_epoch_s)))
                    continue;
                population_parked_[point] = std::move(placement);
                population_respawns_kept_.insert(point);
                spdlog::info("[Population] {} died before the restart; it stands again in {:.0f} s (kept respawn)",
                             point, record.respawn_at_epoch_s - clocks.wall_now_s);
            }
            // A kept row whose point stood at load (it was due) has done its
            // work. A row for a point this population does not have stays,
            // for the population that has it.
            for (const auto& [point, record] : kept_respawns)
                if (!waiting_points.count(point) && points.count(point)) forget_population_respawn(point);
            spdlog::info("[Population] Respawn: {}; {} points", creature_ai().describe_respawn(),
                         population_slots_.size());
        } else {
            spdlog::info("[Population] Respawn: {}", creature_ai().describe_respawn());
        }
        size_t layout_gates_joined = 0;
        population_gates_ = aoc::world::world_population_gates(config_.design_directory / "population-gates.json",
                                                               config_.design_directory / "zois.json",
                                                               node_layout_gates_, &layout_gates_joined);
        {
            const size_t normalized = aoc::world::SephillionGatePolicy::normalize_tier_filters(population_gates_);
            size_t gated_haunts = 0;
            size_t gated_siblings = 0;
            for (const auto& [actor, entry] : population_actors_) {
                (void)actor;
                if (aoc::world::SephillionGatePolicy::gate_ungated_ashen_haunt(entry.placement, population_gates_))
                    ++gated_haunts;
            }
            for (const auto& [point, parked] : population_parked_) {
                (void)point;
                if (aoc::world::SephillionGatePolicy::gate_ungated_ashen_haunt(parked, population_gates_))
                    ++gated_haunts;
            }
            for (const auto& [slot, alts] : candidate.alternatives) {
                (void)slot;
                gated_haunts += aoc::world::SephillionGatePolicy::gate_slot_alternatives(
                    alts, population_gates_, &gated_siblings);
            }
            if (normalized || gated_haunts || gated_siblings) {
                spdlog::info("[Population] Sephillion gate policy (#1938/#2054): normalized {} overlapping New Aela tier "
                             "filter(s), gated {} ungated Sephillion Ashen Haunt row(s), and bound {} mixed-slot sibling(s) "
                             "to NewAela_is_Levels_0_to_2",
                             normalized, gated_haunts, gated_siblings);
            }
        }
        for (const auto& [twin, source] : hunting_mix.twins) population_gates_.share(twin, source);
        if (node_layout_gates_.gated())
            spdlog::info("[Population] gates: {} of the node layouts' {} gated rows join them "
                         "(design/node-layout-gates.json)", layout_gates_joined, node_layout_gates_.gated());
        {
            const auto unmodelled = population_gates_.unmodelled();
            spdlog::info("[Population] gates: {} filters over {} rows (design/population-gates.json); {} of the rows also "
                         "carry conditions this server has no model for (culture, node type, biome, weather, "
                         "tags) and stand on the rest; {} carry a level range that names no node",
                         population_gates_.filters(), population_gates_.gated(), unmodelled.rows_with_other_conditions,
                         unmodelled.rows_with_nodeless_level_range);        }
        trader_sites_ = std::move(traders);
        // One line per trader, and one for each the catalog names that the
        // population did not stand up -- a trading.json without its row, or
        // a population named on the command line.
        for (const auto& [interactable, site] : trader_sites_) {
            const auto* outpost = trade_catalog().outpost(site.outpost);
            spdlog::info("[Trade] The {} of {} stands as {} actor={:#x} interactable={:#x}",
                         trade_catalog().vendor().display_name, outpost->display_name, site.placement_id,
                         site.actor.ObjectId, interactable);
        }
        for (const auto& outpost : trade_catalog().outposts())
            for (const auto& id : outpost.trader_population_ids)
                if (std::none_of(trader_sites_.begin(), trader_sites_.end(),
                                 [&](const auto& site) { return site.second.placement_id == id; }))
                    spdlog::warn("[Trade] {} is not in the population; {} has no trader", id, outpost.display_name);
        // What G opens at them (dialogue.inl), said once, or why it opens nothing.
        if (!trader_sites_.empty()) log_trader_dialogue();
        // The vendors, one line each, and any the catalog names that did not
        // stand (vendors.inl).
        vendor_sites_ = std::move(vendors);
        log_vendors_standing();
        // The starting areas' characters, one line each that talks, and any
        // of the catalog's that stood nowhere (starter_npcs.inl).
        starter_npc_sites_ = std::move(starters);
        log_starter_npcs_standing();
        // The harbours' NPCs, one line each that talks, and any of the
        // catalog's that stood nowhere (harbours.inl).
        harbour_sites_ = std::move(harbours);
        log_harbours_standing();
        population_alternatives_ = std::move(candidate.alternatives);
        population_slot_rolls_ = std::move(candidate.rolls);
        population_radius_cm_ = candidate.visibility_radius_cm;
        population_file_radius_cm_ = population_radius_cm_;
        // How far a creature is opened on a connection: the file's radius unless AOC_POPULATION_RADIUS_CM asks for
        // retail's own, its ReplicationGraph's CharacterNetRelevancyRadius of 100 m at the Balanced tier
        // (docs/world-partition-and-relevancy.md). The world objects keep the file's (`population_file_radius_cm_`).
        if (relevancy_tiers_on()) {
            population_radius_cm_ = tiered_population_radius_cm();
            spdlog::info("[Relevancy] tiers on (AOC_RELEVANCY_TIERS): {} to start, other players within {:.0f} m, "
                         "creatures within {:.0f} m", aoc::relevancy::name_of(relevancy_tiers_.tier()),
                         player_radius_cm() / 100.0, population_radius_cm_ / 100.0);
        } else if (const auto radius = aoc::config::dev_settings::uint("AOC_POPULATION_RADIUS_CM")) {
            population_radius_cm_ = static_cast<double>(radius);
            spdlog::info("[Population] creatures open within {:.0f} m (AOC_POPULATION_RADIUS_CM), not the file's {:.0f} m",
                         population_radius_cm_ / 100.0, population_file_radius_cm_ / 100.0);
        }
        population_opens_per_tick_ = candidate.opens_per_tick;
        population_tick_ms_ = candidate.tick_ms;
        for (const auto& [region, count] : candidate.region_counts)
            spdlog::info("[Population] region={} slots={}", region, count);
        population_initialized_ = true;
        if (freehold_mob_clearance_.indexed_slot_count() > 0) {
            if (const auto owned = freeholds_.owned_estate_ids()) {
                freehold_mob_clearance_.sync_claimed(*owned);
                spdlog::info("[Population] Freehold clearance at load: {} claimed estate(s) holding {} wilderness slot(s)",
                             freehold_mob_clearance_.claimed_estate_count(), freehold_mob_clearance_.held_count());
            }
        }
        apply_population_gates("at the load", true);
        if (candidate.renamed)
            spdlog::info("[Population] {} placements carry a name of their own, not their Blueprint's",
                         candidate.renamed);
        spdlog::info("[Population] {}: accepted {} monsters, radius {} cm; source respawn enabled, aggro and chase on; source {}",
            candidate.name, population_actors_.size(), population_radius_cm_, population_path.string());
        // The ground round the starting areas, read and every spawn point in
        // view of them placed now, at start, rather than on the combat thread
        // when the first player logs in (npc_movement.inl).
        warm_ground_near_starts();
        // And the line-of-sight test over that ground, with its line, now
        // rather than at the first notice (npc_sight.inl).
        npc_sight();
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Population] Configuration rejected (startup aborted): {}", error.what());
        return false;
    }
}



bool GameServer::npc_observed(const ClientState& cs, uint64_t actor) const {
    if (!population_actors_.count(actor)) {
        // A wagon's body (CaravanDamage::body): observed by the connections that hold the wagon, its open whole -- the same view a hit confirmation and `watching` go by.
        if (caravans_.is_wagon(actor)) {
            const auto view = cs.caravan_views.views.find(actor);
            return view != cs.caravan_views.views.end() && view->second.delivery.opened;
        }
        // A ship's hull (docs/boats.md 4.15): observed by the connections that hold the ship whole, its owner's and every view with
        // its parts sent (`ship_known_to`); parked ships stay observed by their viewers (#1939); a stale one by nobody.
        if (is_ship_hull(actor)) {
            if (const auto owner = ship_hull_owner(actor)) {
                const auto* client = clients_.find(*owner);
                return client && ship_known_to(cs, *client->active_boat);
            }
            if (const auto* parked = parked_ships_.find_by_actor(actor)) {
                return ship_known_to(cs, parked->boat);
            }
            return false;
        }
        // A plot's NPC (PlotActors): observed once its open went through on this connection.
        if (plot_actors_ && plot_actors_->npc_position(actor)) return plot_actors_->npc_open(cs, actor);
        return true; // existing roster/GM behavior
    }
    const auto it = cs.population_views.find(actor);
    return it != cs.population_views.end() && it->second.opened;
}


// Lets every connection go of an actor's open view: closed on the wire where
// it was open, forgotten either way. A rerolled actor is a different
// creature in the same slot and nothing can change it in place, which is why
// this is its own function -- a harvested actor needs the same thing done to
// it without also being a reroll. Each connection's part, its corpse loot
// forgotten with it, is `let_go_of_population_view` (below).
void GameServer::drop_population_views(uint64_t actor) {
    for (auto& [client_key, cs] : clients_) let_go_of_population_view(cs, client_key, actor);
}


// Draws again for the point this actor stands on, and says whether the
// creature changed.
//
// A respawn used to put the same creature back at full health, which is right
// for a point with one candidate and wrong for the 24609 that have several: a
// Grim Harvester sits at eight percent among ordinary skeletons, and drawing
// once at load left it standing there for the life of the server. The source
// means roughly one spawn in twelve.
//
// When the draw lands on a different creature the actor cannot simply stand
// back up: it is a different class with a different body and name, so what
// every connection holds open has to be closed and let go. The population tick
// opens it again as whatever it now is.
// The draw itself, for `current`'s point, with nothing else done: the
// placement drawn -- dressed if it is a starting-area character, its health
// and its carcass ids its own -- when it is another creature (another class,
// or its class with another rare-spawn tag); nothing when the draw keeps the
// creature (`aoc::world::draw_keeps_creature`), the point has one candidate,
// the roll falls in the part of the point that stands empty, or the drawn
// class's health cannot be had. `starter` says which starting-area character
// it was dressed as.
// Shared by the in-place reroll below and a successor's stand-up (round 2,
// stage 4, `stand_population_successor`).
std::optional<aoc::world::NpcPlacement> GameServer::draw_population_placement(const aoc::world::NpcPlacement& current,
                                                                  const aoc::world::StarterNpc** starter) {
    if (starter) *starter = nullptr;
    const auto slot = population_alternatives_.find(current.spawn_slot);
    if (slot == population_alternatives_.end() || slot->second.size() < 2) return std::nullopt;
    std::vector<double> chances;
    std::vector<bool> hunting;
    for (const auto& choice : slot->second) {
        chances.push_back(choice.chance);
        hunting.push_back(aoc::world::huntable(choice.placement));
    }
    // The hunt_share live rate as it is now, as the load applies it (docs/monster-population.md, "Fewer huntables").
    chances = aoc::world::hunt_share_chances(std::move(chances), hunting,
                                             aoc::live_rates::factor(aoc::live_rates::Rate::HuntShare));
    // Over a hundred rather than over the total, so a point whose alternatives
    // cover only part of it stands empty for the rest -- the same rule the
    // load uses. Within the kind the slot's load roll gives it unless
    // respawn.redraw_kind is on (docs/monster-population.md, "A slot keeps its kind").
    const auto rolled = population_slot_rolls_.find(current.spawn_slot);
    const size_t selected = aoc::world::respawn_alternative(
        chances, hunting, rolled == population_slot_rolls_.end() ? -1.0 : rolled->second,
        (static_cast<double>(population_random_()) / 4294967296.0) * 100.0, !creature_ai().respawn.redraw_kind);
    if (selected == aoc::world::kNoAlternative) return std::nullopt;   // stays what it is; emptying it needs a despawn
    const auto& drawn = slot->second[selected].placement;
    // Said either way. A draw that keeps the creature is the common outcome --
    // three in four at a 75/25 point -- and without a line for it there is no
    // telling that outcome from the draw never happening at all.
    spdlog::debug("[Population] {} draws {} of {} at {:.0f}% ({})",
                  current.id, drawn.archetype, slot->second.size(),
                  chances[selected],
                  aoc::world::draw_keeps_creature(current, drawn) ? "unchanged" : "changed");
    // The class and the rare-spawn tag its spawn records give it: an untagged alternative of a tagged creature's class is
    // another creature to the kill rewards (docs/monster-population.md, "The rare-spawn tag").
    if (aoc::world::draw_keeps_creature(current, drawn)) return std::nullopt;
    return dress_population_alternative(drawn, starter);
}


// An alternative of a slot, made ready to stand: dressed if it is a starting-area character, its health and its
// carcass ids its own. Nothing when its class's health cannot be had.
std::optional<aoc::world::NpcPlacement> GameServer::dress_population_alternative(const aoc::world::NpcPlacement& drawn,
                                                                     const aoc::world::StarterNpc** starter) {
    if (starter) *starter = nullptr;
    auto placement = drawn;
    // A starting-area character drawn again is dressed again: the
    // alternatives are kept as the file has them (starter_npcs.inl).
    const auto* dressed = stamp_starter_npc(placement);
    // What that did not dress takes a face of its class's pool, as at load (world/npc_face.h).
    aoc::world::dress_npc_face(placement, npc_outfits());
    placement.health = 0;
    ensure_stat_design();
    scale_population_level(placement);
    if (stat_design_ && placement.monster_definition) {
        const auto health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype,
            placement.level, placement.elite_rank, &placement.monster_definition->weights,
            placement.monster_definition->stat_scaling), placement.world_boss_tuned);
        if (health > 0) placement.health = health;
    }
    if (placement.health <= 0) return std::nullopt;   // rather the old creature than a broken one
    // `drawn` came from `population_alternatives_`, which never carries the
    // hunting-carcass ids (only `candidate.placements` does at load) --
    // stamped again here so a reroll into a different "Hunting_" archetype
    // still gets its own ids instead of silently losing them.
    stamp_hunting_ids(placement);
    placement.ability_records = placement.monster_definition
        ? monster_ability_records(*placement.monster_definition)
        : decltype(placement.ability_records){};
    if (starter) *starter = dressed;
    return placement;
}


bool GameServer::reroll_population_actor(uint64_t actor) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return false;
    const aoc::world::StarterNpc* starter = nullptr;
    auto drawn = draw_population_placement(entry->second.placement, &starter);
    if (!drawn) return false;
    return stand_population_alternative(actor, std::move(*drawn), starter, false);
}


// The actor becomes `placement`, another alternative of its slot, whole: what a reroll does once the draw is made,
// and what the gates do to a creature that closes while an open gated alternative of its slot is there
// (`redraw_population_actor`). `gate_driven` only quietens the log: a gate pass can do thousands at dusk.
bool GameServer::stand_population_alternative(uint64_t actor, aoc::world::NpcPlacement placement,
                                  const aoc::world::StarterNpc* starter, bool gate_driven) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return false;
    // The GUIDs minted at load carry an appearance GUID only if whatever
    // stood here first was modular (`NpcEmitter::mint`,
    // src/net/npc/npc_emitter.cpp:172-183), and a reroll used to keep them
    // unchanged: a point that loaded as a mesh class and drew a modular one
    // opened with no NPCAppearanceComponent, a nameplate over nothing
    // (docs/open-defects.md). `mint` derives every other GUID from the
    // block's base alone, so re-minting from the actor's own id reproduces
    // them bit-for-bit and only lets the appearance GUID appear or go with
    // the drawn class.
    const bool had_appearance = entry->second.guids.appearance.ObjectId != 0;
    const uint64_t old_interactable = entry->second.guids.interactable.ObjectId;
    entry->second.guids = aoc::net::NpcEmitter::mint(
        aoc::protocol::PlayerNetGuidBlock{actor}, 6, aoc::world::placement_has_appearance(placement));
    const bool has_appearance = entry->second.guids.appearance.ObjectId != 0;
    // The re-mint above starts every GUID afresh, the interactable one
    // included, and `mint` reserves it again at actor+24 as the load path's
    // does -- so a reroll into a "Hunting_" archetype opens with its carcass
    // IC, and a starter NPC drawn here with its dialogue's.
    spdlog::log(gate_driven ? spdlog::level::debug : spdlog::level::info,
                 "[Population] {} comes back as {} ({} -> {}) actor={:#x}{}",
                 entry->second.placement.id, placement.id,
                 entry->second.placement.archetype, placement.archetype, actor,
                 had_appearance == has_appearance ? "" :
                     (has_appearance ? ", appearance component added" : ", appearance component dropped"));
    entry->second.placement = placement;
    // F on it follows the character drawn (starter_npcs.inl): the old one's
    // dialogue goes with it, and the new one's comes when it talks -- an Aela
    // Gateway settler's 50/50 slot no longer opens whoever stood there first.
    if (starter_npc_sites_.erase(old_interactable) || starter) {
        if (starter && placement.interactable)
            starter_npc_sites_[entry->second.guids.interactable.ObjectId] =
                StarterNpcSite{starter->key, entry->second.guids.actor, entry->second.guids.interactable};
        spdlog::info("[StarterNpc] {} comes back as {}{}", entry->second.placement.id,
                     starter ? starter_npc_words(*starter) : placement.id,
                     starter && placement.interactable ? ", and F on it opens its dialogue" : ", which does not talk");
    }
    // The new creature, whole: its class, level, rank, health and
    // definition, and with the definition whom it may harm and what it
    // swings, which are asked of that (`npc_hostility`, `npc_rotation`).
    // `replace`, not `add`: `add` is a no-op for an actor already registered
    // (npc_combat.h, by design -- a re-bootstrap must not heal what a player
    // hurt), which left a dead actor dead forever once it rerolled into
    // another species, since this caller (`due_to_respawn`'s own loop,
    // game_server.h) skips `npc_combat().respawn()` whenever a reroll
    // returns true (live "dead=false" report, 2026-09-24). `replace` erases
    // first, so the new creature starts fresh at full health instead. This
    // used to be `add`, which left the corpse the old class and opened the
    // new one at the old one's health -- past the new maximum, which the
    // emitter refused by throwing, on the combat thread, where nothing
    // caught it (docs/open-defects.md).
    npc_combat_.replace(placement, actor);
    // Its zone again: the same point, but the new class may be a quest prop.
    settle_creature_zone(actor, placement);
    // And it stands up with no grudge, as a respawn does (`NpcAggro::forget`,
    // retail's `ClearHateAndAggro`) -- the caller's own `forget` after
    // `npc_combat().respawn()` is skipped whenever a reroll returns true, so
    // this is the only one a rerolled actor gets.
    npc_aggro_.forget(actor);
    // And none of the old creature's own state either -- its adjusted aggro
    // radius, its detection, its regeneration's carry: a new class is a new
    // spawn (npc_movement.inl, `forget_creature_ai`).
    forget_creature_ai(actor);
    ++npc_spawn_counts_[actor];
    npc_stood_up_at_[actor] = std::chrono::steady_clock::now();
    // Facing its placement's way: the next open reads `npc_facing_`, which
    // holds wherever the old creature's last chase turned it.
    npc_facing_.erase(actor);
    // Its own gate: the alternatives of a slot are different population instances, so the new creature may be
    // gated where the old one was not, or the other way round (apply_population_gates judges only on a change).
    sync_population_gated_index(actor, entry->second.placement.id);
    judge_population_gate(actor, entry->second);
    const auto& g = entry->second.guids;
    npc_combat_.bind(actor, g.components[5].ObjectId, g.components[3].ObjectId,
        g.floating_text.ObjectId, g.collision_cylinder.ObjectId,
        g.actor.ServerId, g.actor.Randomizer, 0, g.components[4].ObjectId);
    auto* combatant = npc_combat_.mutable_find(actor);
    combatant->stat_array_key = 1;
    combatant->open_ability_records = entry->second.placement.ability_records;
    apply_npc_spawn_effects(actor);
    detach_attached_character(actor, "its owner was redrawn");
    stand_attached_character(actor);
    index_patrol_route(actor, entry->second.placement);
    // Let every connection go of it. Closed rather than left open: the class
    // travels in the open bunch and nothing can change it in place.
    drop_population_views(actor);
    return true;
}


// One connection lets go of a population actor: closed when it was open,
// and its view dropped either way, so the tick opens it again as whatever it
// is now -- a rerolled creature's new class, a trader's new IC variant
// (`!tradeic`, trading.inl), a corpse taken away (mob_loot.inl).
// `drop_population_views` is this for every connection.
void GameServer::let_go_of_population_view(ClientState& cs, const std::string& client_key, uint64_t actor) {
    // Its corpse's loot goes with the actor; a reopen sends it again.
    cs.corpse_loot_sent.erase(actor);
    attached_characters_.forget_sent(actor, cs.population_attach_sent);
    const auto view = cs.population_views.find(actor);
    if (view == cs.population_views.end()) return;
    // A close that did not go out leaves the old actor on the client's
    // channel; the index can never be opened again there, and the actor is
    // not opened again on this connection at all (stranded,
    // PopulationChannelPool::abandon) -- the new one shows to this player
    // only after a reconnect.
    if (view->second.opened) close_or_abandon_population_channel(cs, client_key, channel_for(cs, actor, 0), actor);
    cs.population_views.erase(view);
}


// ── Round 2, stage 4: the respawn is a new actor ────────────────────────────
//
// Retail's respawn (SEEN, the Lance Feb 7 guard capture; world/population_slots.h)
// is a new actor at the point, opened like any first open on a channel of
// its own with a NetGUID block of its own, its respawn time after the death;
// the corpse is its own actor still, on its own channel, until its own clock
// closes it Destroyed. With `respawn.independent_of_corpse`, that: a death is
// noted on the point at once (`note_population_death`, every combat pass,
// whatever killed it); the successor stands up when the point's time comes
// (`stand_population_successor`); the corpse lies until its loot's clock is
// done (mob_loot.inl) and is then retired whole (`retire_population_corpse`).
// Off: the one actor per point stands back up in place once its corpse has
// gone, as before (the respawn loop in game_server.h).

/// Whether a population creature's point stands a new actor after its death.
/// Not a hunting carcass (untouchable; its harvest kills it and it stands
/// back up in place, its carcass IC reopened -- the carcass captures are too
/// short to show retail's), and not a quest pawn (its quest object is bound
/// to the actor at load, quest_objects.inl): both keep the in-place respawn.
bool GameServer::population_respawns_anew(const aoc::world::NpcPlacement& placement,
                                     const aoc::world::NpcCombatant& npc) {
    return !npc.untouchable && !placement.hunting_interactable_component_def &&
           placement.id.rfind("population:questpawn:", 0) != 0;
}

/// The same, by actor. A gate-closed actor is not alive (`NpcCombatant::gated`),
/// so a close is not a death and does not start a successor here.
bool GameServer::population_respawns_anew(uint64_t actor) const {
    const auto entry = population_actors_.find(actor);
    const auto* npc = npc_combat_.find(actor);
    return entry != population_actors_.end() && npc &&
           population_respawns_anew(entry->second.placement, *npc);
}


/// One population actor into the open pass's grid, just after it went into
/// `population_actors_` (`in`), or out of it just before it leaves (the grid
/// holds pointers into the map). Filed where it is rather than the grid built
/// again: a successor and a corpse that goes each did that, a walk over every
/// population actor. A grid that does not match the map (not built yet, or a
/// change that came by some other way) is left for its next full build,
/// which `population_open_candidates` makes when the sizes disagree.
void GameServer::population_grid_file(uint64_t actor, bool in) {
    const auto found = population_actors_.find(actor);
    const bool matches = found != population_actors_.end() && population_index_.valid() &&
                         population_index_.size() + (in ? 1 : 0) == population_actors_.size();
    if (!matches) {
        population_index_.invalidate();
        population_always_relevant_.clear();
        return;
    }
    const auto& item = *found;
    if (in) {
        population_index_.insert({item.first, item.second.placement.x_cm, item.second.placement.y_cm, &item});
        if (is_always_relevant_actor(item.second.placement) &&
            std::find(population_always_relevant_.begin(), population_always_relevant_.end(), &item) ==
                population_always_relevant_.end()) {
            population_always_relevant_.push_back(&item);
        }
    } else {
        population_index_.remove(item.first, item.second.placement.x_cm, item.second.placement.y_cm);
        population_always_relevant_.erase(
            std::remove(population_always_relevant_.begin(), population_always_relevant_.end(), &item),
            population_always_relevant_.end());
    }
}


/// The point's kept respawn row goes (world.population_respawns): its
/// successor stood, or it was due when the server loaded. A failure is only
/// logged; the row then stands the point up early at the next load, as no
/// row would.
void GameServer::forget_population_respawn(const std::string& point) {
    population_respawns_kept_.erase(point);
    try {
        population_respawn_store_.forget(point);
    } catch (const std::exception& error) {
        spdlog::error("[Population] {}: could not drop its kept respawn ({})", point, error.what());
    }
}


/// A population creature's death, noted on its point: the point waits for
/// its successor from now, `respawn_seconds` (rolled at the death) after it;
/// the corpse never stands back up itself; and it has a corpse record, so
/// that its clock takes it away. False for anything that is not such a
/// death: not a population creature, not dead, a carcass or quest pawn, or no
/// longer its point's creature. A gate close is not a death.
bool GameServer::note_population_death(uint64_t actor) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return false;
    const auto* npc = npc_combat_.find(actor);
    if (!npc || npc->alive() || npc->died_at.time_since_epoch().count() == 0) return false;
    // A gate close is not a death: gated folds into alive(), and the close does not stamp died_at.
    if (!population_respawns_anew(entry->second.placement, *npc)) return false;
    const auto died_at = npc->died_at;
    const auto respawn_seconds = npc->respawn_seconds;
    if (!population_slots_.died(actor, died_at, respawn_seconds)) {
        // A GM's spawn (`spawn_for_gm`) has no point to wait on, but its body still goes on its clock: a kill that
        // rolled no player's loot (a pet's, a field's, a creature's) leaves it nothing on it, gone 15 s on, and retired.
        if (entry->second.placement.id.rfind("gm-", 0) == 0) ensure_population_corpse(actor, died_at);
        return false;
    }
    npc_combat_.never_respawn(actor);
    ensure_population_corpse(actor, died_at);
    if (aoc::world::respawn_is_kept(respawn_seconds)) {
        // A world boss's days outlive a restart (docs/monster-population.md
        // "Long respawns"): its point's respawn in wall time.
        const double died_wall_s = aoc::world::RespawnClocks::now().wall_of(died_at);
        const auto* point = population_slots_.key_of(actor);
        if (point) {
            try {
                population_respawn_store_.save({*point, died_wall_s, died_wall_s + respawn_seconds});
                population_respawns_kept_.insert(*point);
            } catch (const std::exception& error) {
                spdlog::error("[Population] {}: could not keep its {} s respawn ({}); a restart stands it up at once",
                              *point, respawn_seconds, error.what());
            }
        }
    }
    if (respawn_seconds > 0)
        spdlog::info("[Population] {} actor={:#x} dies: a new {} stands at its point in {} s, its corpse lies on its own "
                     "clock", entry->second.placement.id, actor, entry->second.placement.archetype, respawn_seconds);
    else
        spdlog::info("[Population] {} actor={:#x} dies: its respawn is 0, nothing stands at its point again",
                     entry->second.placement.id, actor);
    return true;
}


/// Every combat pass, before the respawn loop (game_server.h): the deaths
/// since the last pass noted on their points, then each point whose time has
/// come stands its successor up. The death journal is drained either way, so
/// it never grows with the switch off.
void GameServer::tick_population_slots(std::chrono::steady_clock::time_point now) {
    const auto deaths = npc_combat_.take_deaths();
    // The world events' creatures, every death whatever the switch (dynamic_events.inl): never stood up again, a corpse
    // on its clock, and the kill to its run.
    note_dynamic_event_deaths(deaths);
    // The creatures an effect stood, likewise (creature_adds.inl): never stood up again, a corpse on its clock.
    note_creature_add_deaths(deaths);
    // Notify world-boss encounter services BEFORE attached characters are retired so Tumok's planted Totem Tree
    // death and Firebrand boss/minion deaths still find their live links.
    for (const auto dead_actor : deaths) {
        if (firebrand_encounter_) {
            if (firebrand_encounter_->is_owned_minion(dead_actor)) {
                firebrand_encounter_->on_minion_died(dead_actor);
            }
            if (firebrand_encounter_->has_encounter(dead_actor)) {
                auto* fight = npc_aggro_.find(dead_actor) ? &npc_aggro_.fight(dead_actor) : nullptr;
                firebrand_encounter_->on_boss_reset(dead_actor, fight ? &fight->dragon : nullptr);
            }
        }
        if (tumok_mushrooms_) {
            tumok_mushrooms_->on_mushroom_gone(dead_actor);
            tumok_mushrooms_->on_owner_reset(dead_actor);
        }
        if (const auto owner = attached_characters_.owner_of_attached(dead_actor);
            owner && attached_characters_.is_planted(dead_actor)) {
            notify_tumok_tree_died(*owner, now);
        }
    }
    // An attached character closes with its owner, before the respawn switch: the tree is gone when the shaman dies
    // (AttachedCharacterService::deaths: owners first, so a tree that died in the same tick is retired with its owner).
    attached_characters_.deaths(deaths);
    if (!creature_ai().respawn.independent_of_corpse || population_slots_.size() == 0) return;
    for (const auto actor : deaths) note_population_death(actor);
    for (const auto& point : population_slots_.due(now)) stand_population_successor(point, now);
}


/// The sites a talking or trading NPC is found by (its InteractableComponent's
/// ObjectId), moved from the creature that died to the one standing up in
/// its place: the same character keeps its trade, its stall and its
/// dialogue. A different class drawn there keeps none of
/// them, but its own dialogue where it is a starting-area character.
void GameServer::move_population_sites(uint64_t old_interactable, const aoc::net::NpcNetGuids& guids, bool same_class,
                           const aoc::world::StarterNpc* drawn_starter, const aoc::world::NpcPlacement& placement) {
    const auto move = [&](auto& sites) {
        const auto it = sites.find(old_interactable);
        if (it == sites.end()) return;
        auto site = it->second;
        sites.erase(it);
        if (!same_class) return;
        site.actor = guids.actor;
        site.interactable = guids.interactable;
        sites.emplace(guids.interactable.ObjectId, std::move(site));
    };
    move(trader_sites_);
    move(vendor_sites_);
    move(starter_npc_sites_);
    move(harbour_sites_);
    if (!same_class && drawn_starter && placement.interactable)
        starter_npc_sites_[guids.interactable.ObjectId] =
            StarterNpcSite{drawn_starter->key, guids.actor, guids.interactable};
}


/// The creature that stands up at `point` after its last one died: drawn
/// again for the point (`draw_population_placement`), minted on a NetGUID
/// block of its own ("npc:<point>#<n>"), registered whole and at full health
/// at its placement, and opened by the population tick like any first open,
/// on a channel of its own. The corpse is not touched: it lies until its own
/// clock (mob_loot.inl). Outside the point's hours of the day it waits on,
/// asked again every two seconds.
void GameServer::stand_population_successor(const std::string& point, std::chrono::steady_clock::time_point now) {
    const auto* slot = population_slots_.find(point);
    if (!slot || !slot->waiting) return;
    const uint64_t dead = slot->actor;
    const auto died_at = slot->died_at;
    // What it stands up from: the corpse's placement, or the one kept when
    // the corpse went first.
    aoc::world::NpcPlacement base;
    if (const auto it = population_actors_.find(dead); it != population_actors_.end()) {
        base = it->second.placement;
    } else if (const auto parked = population_parked_.find(point); parked != population_parked_.end()) {
        base = parked->second;
    } else {
        spdlog::error("[Population] {}: nothing to stand up from (actor {:#x} and its placement are gone); the point "
                      "stays empty", point, dead);
        population_slots_.give_up(point);
        return;
    }
    // The one gate (design/population-gates.json), not a second hour table. Retail's draw first, then the slot rule on
    // what it gave: a closed creature is replaced by an open gated alternative of its slot (a day pack's point at
    // night stands the night pack), else held -- a drawn one stands held (judged below), the dead one's own class
    // waits for its gate to open.
    const aoc::world::StarterNpc* drawn_starter = nullptr;
    auto drawn = draw_population_placement(base, &drawn_starter);
    bool same_class = !drawn;
    auto placement = drawn ? std::move(*drawn) : base;
    if (!population_gate_open(placement)) {
        const aoc::world::StarterNpc* open_starter = nullptr;
        if (auto open_one = slot_rule_alternative(placement, &open_starter)) {
            placement = std::move(*open_one);
            drawn_starter = open_starter;
            same_class = false;
        } else if (!drawn) {
            population_slots_.defer(point, now + std::chrono::seconds(2));
            return;
        }
    }
    const auto block_key = fmt::format("npc:{}#{}", point, population_slots_.next_spawn(point));
    const auto block = allocate_player_block(block_key, /*quiet=*/true);
    if (!block.is_valid()) {
        spdlog::error("[Population] {}: no NetGUID block for its successor ({}); asked again in a minute", point,
                      block_key);
        population_slots_.defer(point, now + std::chrono::seconds(60));
        return;
    }
    auto guids = aoc::net::NpcEmitter::mint(block, 6, aoc::world::placement_has_appearance(placement));
    const uint64_t actor = guids.actor.ObjectId;
    if (!population_slots_.stood(point, actor)) {
        spdlog::error("[Population] {}: its successor {:#x} could not take the point; the point stays empty", point,
                      actor);
        native_pc_allocator_.release_player_block(block_key);
        population_slots_.give_up(point);
        return;
    }
    population_parked_.erase(point);
    if (population_respawns_kept_.count(point)) forget_population_respawn(point);
    // Registered whole, as the load registers a creature: its combat state at
    // full health, its zone, its wire bindings. A same-class successor copies
    // the corpse's placement, whose offset is the node level at its death;
    // re-read the curve in case the node moved, and rebuild health if it did.
    {
        const int before = placement.level;
        scale_population_level(placement);
        if (placement.level != before && stat_design_ && placement.monster_definition)
            placement.health = aoc::live_rates::world_boss_health(npc_stats().max_health(*stat_design_, placement.archetype, placement.level,
                                                      placement.elite_rank, &placement.monster_definition->weights,
                                                      placement.monster_definition->stat_scaling), placement.world_boss_tuned);
    }
    npc_combat_.add(placement, actor);
    settle_creature_zone(actor, placement);
    npc_combat_.bind(actor, guids.components[5].ObjectId, guids.components[3].ObjectId, guids.floating_text.ObjectId,
                     guids.collision_cylinder.ObjectId, guids.actor.ServerId, guids.actor.Randomizer, 0,
                     guids.components[4].ObjectId);
    if (auto* npc = npc_combat_.mutable_find(actor)) npc->stat_array_key = 1;
    move_population_sites(dead + kHuntingInteractableOffset, guids, same_class, drawn_starter, placement);
    // A new spawn: its set level rolled again, its tree's clock started.
    ++npc_spawn_counts_[actor];
    npc_stood_up_at_[actor] = now;
    const auto& entry = population_actors_.emplace(actor, PopulationActor{placement, guids, point, block_key})
                            .first->second;
    sync_population_gated_index(actor, entry.placement.id);
    // Its own gate, as a reroll judges its new creature (reroll_population_actor): held when a closed drawn creature
    // has no open gated alternative; apply_population_gates judges only on a change of hour or levels.
    judge_population_gate(actor, entry);
    const bool held = population_gate_closed_.count(actor) > 0;
    population_grid_file(actor, true);
    index_patrol_route(actor, entry.placement);
    // The load's manifest line, so the population panel and
    // tools/verify_population_cycle.py (PLACED, STATE) know the new actor.
    spdlog::info("[Population] {} actor={:#x} class={} level={} HP={} position=({},{},{}) region={}",
                 entry.placement.id, actor, entry.placement.archetype, entry.placement.level, entry.placement.health,
                 entry.placement.x_cm, entry.placement.y_cm, entry.placement.z_cm,
                 entry.placement.region.empty() ? "-" : entry.placement.region);
    // A successor a gate holds has not stood up: no respawn line, no revive event (tools/verify_population_cycle.py
    // would see a stand that did not happen); it stands, and says so then, when the gate opens. Its tree stands either way.
    stand_attached_character(actor);
    if (held) return;
    const bool corpse_lies = npc_combat_.find(dead) != nullptr;
    spdlog::info("[Population] {} respawned actor={:#x} ch=0 region={} -- a new actor {:.1f} s after the death of "
                 "{:#x}{}, {}", entry.placement.id, actor, entry.placement.region.empty() ? "-" : entry.placement.region,
                 std::chrono::duration<double>(now - died_at).count(), dead,
                 same_class ? "" : fmt::format(" ({} drawn for the point)", entry.placement.archetype),
                 corpse_lies ? "whose corpse still lies" : "whose corpse has gone");
    if (const auto* npc = npc_combat_.find(actor)) note_event(actor, "revive", {}, {}, npc->health);
}


/// One connection lets go of a corpse that is retired for good: closed
/// Destroyed where anything of its open went out (retail's corpse close,
/// reason 0, pkt 2192), its channel back to the pool either way, its view and
/// what was kept for it forgotten. Unlike `let_go_of_population_view`, a
/// partial open's channel is let go too: the actor never comes back.
void GameServer::retire_population_view(ClientState& cs, const std::string& client_key, uint64_t actor) {
    cs.corpse_loot_sent.erase(actor);
    cs.trader_ics.erase(actor);
    if (cs.corpse_window == actor) cs.corpse_window.reset();
    const auto view = cs.population_views.find(actor);
    const bool sent = view != cs.population_views.end() && (view->second.opened || view->second.next > 0);
    const auto channel = cs.population_channels.channel_of(actor);
    if (sent) close_or_abandon_population_channel(cs, client_key, channel, actor);
    else if (channel) release_channel(cs, actor);
    if (view != cs.population_views.end()) cs.population_views.erase(view);
    cs.crowd_control_sent.erase(actor);
    attached_characters_.forget_sent(actor, cs.population_attach_sent);
}


/// A population corpse whose clock is done (mob_loot.inl, `take_corpse_away`):
/// closed on every connection and taken out of the world whole -- its
/// combat state, its AI, its zone, its NetGUID block -- the way a GM's
/// `!despawn` takes a creature off (`take_gm_spawn_off`). Its point is not
/// touched, but where it still waits for its successor the corpse's
/// placement is kept for it.
void GameServer::retire_population_corpse(uint64_t actor, const char* why) {
    detach_attached_character(actor, why);
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return;
    for (auto& [client_key, cs] : clients_) retire_population_view(cs, client_key, actor);
    // A GM's spawn stood in the world (`spawn_for_gm`) leaves the book and its spawner's list with its body.
    if (entry->second.placement.id.rfind("gm-", 0) == 0) forget_gm_spawn(entry->second.placement.id);
    if (const auto* point = population_slots_.key_of(actor)) {
        if (const auto* slot = population_slots_.find(*point); slot && slot->waiting && !slot->never)
            population_parked_.insert_or_assign(*point, entry->second.placement);
    }
    npc_walkers_.erase(actor);
    ambient_walk_.forget(actor);
    unindex_patrol_route(actor);
    npc_leash_.forget(actor);
    npc_facing_.erase(actor);
    npc_turned_at_.erase(actor);
    npc_aggro_.forget(actor);
    npc_aggro_.forget_ignores(actor);
    damage_ledger_.erase(actor);
    forget_creature_ai(actor);
    npc_spawn_counts_.erase(actor);
    creature_zones_.erase(actor);
    corpse_serial_.erase(actor);
    pending_quest_drops_.erase(actor);
    population_failed_opens_.erase(actor);
    corpses_gone_.erase(actor);
    npc_combat_.forget(actor);
    native_pc_allocator_.release_player_block(entry->second.block_key);
    spdlog::info("[Population] {} actor={:#x}: its corpse goes ({}), closed Destroyed on every connection, its NetGUID "
                 "block {} let go", entry->second.placement.id, actor, why, entry->second.block_key);
    population_grid_file(actor, false);
    population_gated_actors_.erase(actor);
    population_actors_.erase(entry);
}


/// A creature `stand_placed_creature` stood goes off the board for good: `retire_population_corpse`, and the gate's note on it let go.
void GameServer::retire_placed_creature(uint64_t actor, const char* why) {
    retire_population_corpse(actor, why);
    population_gate_closed_.erase(actor);
}


/// The hour the gates are judged by: the world clock's when it is engaged (config/world-time.json, or a GM's global
/// `!time`; world_time.inl), else AOC_POPULATION_HOUR -- noon as shipped, so a server whose clients keep their own
/// clocks stands the day-only points and holds the night-only ones.
double GameServer::population_hour() {
    if (world_time_engaged())
        return aoc::world::time_of_day::hour_of(world_clock().game_at(synchronized_seconds()));
    return static_cast<double>(aoc::config::dev_settings::uint("AOC_POPULATION_HOUR") % 24);
}


/// The node levels the gates are judged by: the table once the store has answered, nothing before (a level gate
/// then lets its rows stand). `levels()` itself would load from the store, on the combat thread under client_mu_.
std::optional<std::map<int64_t, uint8_t>> GameServer::population_gate_levels() {
    if (!node_levels_.levels_loaded()) return std::nullopt;
    return node_levels_.levels();
}


GameServer::PopulationGateNow GameServer::population_gate_now() {
    return {population_hour(), population_gate_levels(), world_season_now().season};
}


/// AOC_POPULATION_GATES_OFF unset (as shipped): the gates hold.
bool GameServer::population_gates_enabled() { return !aoc::config::dev_settings::flag("AOC_POPULATION_GATES_OFF"); }


/// AOC_NODE_LAYOUT_POPULATION_OFF unset (as shipped): the node layouts' own population stands
/// (config/monsters/populations/node-layouts.json); 1 leaves it out, as before it was made.
bool GameServer::node_layout_population_enabled() { return !aoc::config::dev_settings::flag("AOC_NODE_LAYOUT_POPULATION_OFF"); }


/// The node whose zone of influence the slot stands in (`zone_node_at`, story_quests.inl), asked once per slot.
std::optional<int64_t> GameServer::population_slot_node(const aoc::world::NpcPlacement& placement) {
    const auto [it, fresh] = population_slot_nodes_.try_emplace(placement.spawn_slot);
    if (fresh)
        if (const auto node = zone_node_at(placement.x_cm, placement.y_cm, placement.z_cm))
            it->second = static_cast<int64_t>(node);
    return it->second;
}


/// Whether the slot stands at its node's level under `world` (world/population_density.h); a level not known yet
/// stands the region's flat density. Not a gate: AOC_POPULATION_GATES_OFF does not open it. A creature with no point
/// of the population (a world event's, a quest set's, an item giver's, a GM's: no spawn slot) is not the density's.
bool GameServer::population_density_open(const aoc::world::NpcPlacement& placement, const aoc::world::PopulationGates::World& world) {
    if (placement.spawn_slot.empty()) return true;
    std::optional<uint8_t> level;
    if (world.node_levels)
        if (const auto node = population_slot_node(placement))
            if (const auto it = world.node_levels->find(*node); it != world.node_levels->end()) level = it->second;
    return population_density_.stands(placement, level);
}


/// A world boss (`NpcPlacement::world_boss`) while the live rate world_bosses is 0: held out, whatever the gates say. Its respawn
/// stands the successor held too (`stand_population_successor` defers or judges it), so it is not back until the switch is.
static bool world_boss_held(const aoc::world::NpcPlacement& placement) {
    return placement.world_boss && !aoc::live_rates::world_bosses_on();
}


/// Recomputes a `world_boss_tuned` actor's health under the current `world_boss_health` live rate so a world boss
/// un-gated after a `world_bosses` 0 -> 1 flip or idling at full HP never stays stuck at its boot-time HP.
/// Returns true when the computed health differed from what the placement or combatant held and was written.
static bool recompute_world_boss_health(const aoc::world::NpcStatCatalog& stats,
                                        const aoc::stats::StatDesignData* design,
                                        aoc::world::NpcPlacement& placement,
                                        aoc::world::NpcCombatant* npc,
                                        bool allow_dead) {
    if (!placement.world_boss_tuned || placement.dummy || !design || !placement.monster_definition) return false;
    const int32_t scaled = aoc::live_rates::world_boss_health(
        stats.max_health(*design, placement.archetype, placement.level, placement.elite_rank,
                         &placement.monster_definition->weights, placement.monster_definition->stat_scaling),
        placement.world_boss_tuned);
    if (scaled <= 0) return false;
    if (npc) {
        const bool full_alive = npc->health > 0 && npc->health == npc->max_health;
        if (!allow_dead && !full_alive) return false;
        const bool changed = placement.health != scaled || npc->max_health != scaled || (full_alive && npc->health != scaled);
        placement.health = scaled;
        npc->max_health = scaled;
        if (full_alive) npc->health = scaled;
        return changed;
    }
    const bool changed = placement.health != scaled;
    placement.health = scaled;
    return changed;
}


/// Whether the placement stands under the gates and the density now.
bool GameServer::population_gate_open(const aoc::world::NpcPlacement& placement) {
    if (population_event_holds_.held(placement.spawn_slot)) return false;  // #1352: a world event stands on it
    if (freehold_mob_clearance_.held(placement)) return false;             // #1908 + #1924: claimed freehold stands on it
    if (world_boss_held(placement)) return false;
    const auto now = population_gate_now();
    if (!population_density_open(placement, now.world())) return false;
    return !population_gates_enabled() || population_gates_.open(placement.id, now.world());
}


/// The slot rule (aoc::world::judge_slot, docs/population-gates.md) for a creature of `current`'s slot under the gates
/// now: the alternative it is redrawn to, dressed to stand, when its own is closed and another alternative of the slot
/// is open and itself gated; nothing when it is kept (open) or held (no such alternative).
std::optional<aoc::world::NpcPlacement> GameServer::slot_rule_alternative(const aoc::world::NpcPlacement& current,
                                                              const aoc::world::StarterNpc** starter) {
    if (starter) *starter = nullptr;
    if (!population_gates_enabled()) return std::nullopt;
    const auto slot = population_alternatives_.find(current.spawn_slot);
    if (slot == population_alternatives_.end() || slot->second.size() < 2) return std::nullopt;
    const auto now = population_gate_now();
    const auto world = now.world();
    // Its density closed (the slot's share, or a star its node does not allow yet): an alternative the density and the
    // gates stand, by the chances, else nothing. The share is the slot's, so only a lower-star alternative can open.
    if (!population_density_open(current, world)) {
        double total = 0;
        std::vector<std::pair<size_t, double>> open;
        for (size_t i = 0; i < slot->second.size(); ++i) {
            const auto& choice = slot->second[i];
            if (population_gates_.open(choice.placement.id, world) && population_density_open(choice.placement, world)) {
                open.emplace_back(i, choice.chance);
                total += choice.chance;
            }
        }
        if (open.empty() || !(total > 0)) return std::nullopt;
        double roll = static_cast<double>(population_random_()) / 4294967296.0 * total;
        size_t pick = 0;
        while (pick + 1 < open.size() && roll >= open[pick].second) roll -= open[pick++].second;
        return dress_population_alternative(slot->second[open[pick].first].placement, starter);
    }
    if (population_gates_.open(current.id, world)) return std::nullopt;
    std::vector<std::string> ids;
    std::vector<double> chances;
    for (const auto& choice : slot->second) {
        ids.push_back(choice.placement.id);
        chances.push_back(choice.chance);
    }
    const auto verdict = aoc::world::judge_slot(population_gates_.describe_slot(ids, chances, world), false,
                                                static_cast<double>(population_random_()) / 4294967296.0);
    if (verdict.kind != aoc::world::SlotVerdict::Kind::Redraw) return std::nullopt;
    return dress_population_alternative(slot->second[verdict.index].placement, starter);
}


/// The slot rule applied to a standing actor: it becomes the open gated alternative of its slot, whole, if there is one.
bool GameServer::redraw_population_actor(uint64_t actor) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return false;
    const aoc::world::StarterNpc* starter = nullptr;
    auto placement = slot_rule_alternative(entry->second.placement, &starter);
    if (!placement || !stand_population_alternative(actor, std::move(*placement), starter, true)) return false;
    ++population_gate_redrawn_;
    return true;
}


/// Judges one actor's gate under `world`: closed, it is let go of on every connection, held out of the opens and
/// not alive to the AI or the respawns (NpcCombatant::gated); a creature caught mid-fight stands back at home,
/// whole, so it comes back as retail's respawn would. Open again, it is let back in. Counts what changed.
void GameServer::judge_population_gate(uint64_t actor, const PopulationActor& entry, const aoc::world::PopulationGates::World& world,
                           bool enabled, size_t& closed, size_t& opened) {
    // The slot rule: a creature whose gate is closed becomes the open gated alternative of its slot if there is one
    // (a Batyard Grem is a Slate Wolf from 20:00 and back at 05:00), and is held below if there is none. Never an
    // ungated alternative. A corpse waits for its respawn (game_server.cpp), which applies the rule once it is gone.
    if ((enabled && !population_gates_.open(entry.placement.id, world)) || !population_density_open(entry.placement, world)) {
        const auto* npc = npc_combat_.find(actor);
        if (npc && npc->health > 0) redraw_population_actor(actor);   // `entry` is the actor's own: now the new creature
    }
    // The density by the node's level holds a slot out the same way (world/population_density.h).
    // #1352: and a live world event standing its own creature on the slot (world/population_event_holds.h).
    const bool open = (!enabled || population_gates_.open(entry.placement.id, world)) &&
                      population_density_open(entry.placement, world) &&
                      !population_event_holds_.held(entry.placement.spawn_slot) &&
                      !freehold_mob_clearance_.held(entry.placement) &&
                      !world_boss_held(entry.placement);
    const bool held = population_gate_closed_.count(actor) > 0;
    auto* npc = npc_combat_.mutable_find(actor);
    if (!open && !held) {
        for (auto& [key, cs] : clients_) let_go_of_population_view(cs, key, actor);
        if (npc && npc->alive()) {
            npc->health = npc->max_health;
            npc->effect_stats.clear();
            npc_aggro_.forget(actor);
            respawn_at_home(*npc);   // npc_movement.inl
        }
        population_gate_closed_.insert(actor);
        ++closed;
    } else if (open && held) {
        population_gate_closed_.erase(actor);
        ++opened;
        if (entry.placement.world_boss_tuned && stat_design_) {
            if (auto it = population_actors_.find(actor); it != population_actors_.end())
                recompute_world_boss_health(npc_stats(), &*stat_design_, it->second.placement, npc, /*allow_dead=*/true);
            if (const uint64_t tree = attached_characters_.tree_of(actor)) {
                if (auto tree_it = population_actors_.find(tree); tree_it != population_actors_.end())
                    recompute_world_boss_health(npc_stats(), &*stat_design_, tree_it->second.placement,
                                                npc_combat_.mutable_find(tree), /*allow_dead=*/true);
            }
        }
    }
    // Every time, not only on a change: a reroll stands a new combatant in the slot (reroll_population_actor).
    if (npc) npc_combat_.set_gated(actor, !open);
    // Its attached character follows (AttachedCharacterService::follow_gate): closed, every connection lets go of it first.
    attached_characters_.follow_gate(actor, open);
}


/// `judge_population_gate` under the gates of now, for one actor on its own (a reroll's or a successor's new creature).
void GameServer::judge_population_gate(uint64_t actor, const PopulationActor& entry) {
    const auto now = population_gate_now();
    size_t closed = 0, opened = 0;
    judge_population_gate(actor, entry, now.world(), population_gates_enabled(), closed, opened);
}


void GameServer::judge_population_slot(const std::string& slot) {
    // Every actor of the slot, by its placement: population_slots_ holds points only with respawn.independent_of_corpse
    // on, and keys a reused spawn_slot "id:<id>". A walk of all of them, at a hold or a release only.
    for (const auto& [actor, entry] : population_actors_)
        if (aoc::freeholds::FreeholdMobClearance::slot_key_of(entry.placement) == slot)
            judge_population_gate(actor, entry);
}

void GameServer::on_freehold_ownership_changed(int64_t estate_id, bool owned) {
    if (freehold_mob_clearance_.indexed_slot_count() == 0) return;
    const auto flipped = freehold_mob_clearance_.set_claimed(estate_id, owned);
    if (!population_initialized_ || flipped.empty()) return;
    for (const auto& slot : flipped) judge_population_slot(slot);
    spdlog::info("[Population] Freehold {:#x} {}: {} wilderness slot(s) {}",
                 estate_id, owned ? "claimed" : "released", flipped.size(),
                 owned ? "held out of the world" : "let back in");
}


void GameServer::sync_population_gated_index(uint64_t actor, const std::string& placement_id) {
    if (!population_gated_index_built_) return;
    if (population_gates_.gates(placement_id)) population_gated_actors_.insert(actor);
    else population_gated_actors_.erase(actor);
}


void GameServer::step_population_gates_pass() {
    auto& pass = pending_gate_pass_;
    if (!pass.active) return;
    const aoc::world::PopulationGates::World world{
        pass.hour, pass.levels_known ? &pass.levels_storage : nullptr, pass.season};
    const size_t end = std::min(pass.actors.size(), pass.cursor + kPopulationGatesPerTick);
    for (; pass.cursor < end; ++pass.cursor) {
        const uint64_t actor = pass.actors[pass.cursor];
        const auto found = population_actors_.find(actor);
        if (found == population_actors_.end()) continue;
        judge_population_gate(actor, found->second, world, pass.enabled, pass.closed, pass.opened);
    }
    if (pass.cursor < pass.actors.size()) return;
    const auto redrawn = population_gate_redrawn_ - pass.redrawn_before;
    if (pass.closed || pass.opened || redrawn)
        spdlog::info("[Population] gates {}: hour {}, season {}, levels {}, {} actors held out of the world, {} let back in, "
                     "{} redrawn to an open alternative, {} held in all",
                     pass.why, pass.hour, aoc::world::season_name(pass.season),
                     pass.levels_known ? "known" : "not loaded yet", pass.closed, pass.opened, redrawn,
                     population_gate_closed_.size());
    pass.active = false;
    pass.actors.clear();
}


/// Judges every population actor's gate under the hour and the node levels of now. `force` walks them all
/// synchronously; a tick pass walks nothing while the hour and the levels are what the last pass judged by, and when
/// they move, drains the gated/held index in bounded slices (`kPopulationGatesPerTick`) across combat ticks so a
/// single game-hour or node-level transition never stalls the combat loop. AOC_POPULATION_GATES_OFF=1 opens them all.
void GameServer::apply_population_gates(const char* why, bool force) {
    if (population_actors_.empty()) return;
    const bool enabled = population_gates_enabled();
    const double hour = population_hour();
    const auto levels = population_gate_levels();
    const auto season = world_season_now().season;
    // The filters' windows are whole hours, so a pass within the same hour and season judges nothing anew.
    if (!force && std::floor(hour) == std::floor(population_gates_hour_) && population_gates_season_ == season &&
        levels.has_value() == population_gates_levels_known_ && (!levels || *levels == population_gates_levels_))
        return;
    population_gates_hour_ = hour;
    population_gates_season_ = season;
    population_gates_levels_known_ = levels.has_value();
    population_gates_levels_ = levels.value_or(std::map<int64_t, uint8_t>{});
    if (force) {
        pending_gate_pass_.active = false;
        pending_gate_pass_.actors.clear();
        population_gated_actors_.clear();
        const aoc::world::PopulationGates::World world{hour, levels ? &*levels : nullptr, season};
        size_t closed = 0, opened = 0;
        const auto redrawn_before = population_gate_redrawn_;
        for (const auto& [actor, entry] : population_actors_) {
            judge_population_gate(actor, entry, world, enabled, closed, opened);
            if (population_gates_.gates(entry.placement.id)) population_gated_actors_.insert(actor);
        }
        population_gated_index_built_ = true;
        const auto redrawn = population_gate_redrawn_ - redrawn_before;
        if (closed || opened || redrawn)
            spdlog::info("[Population] gates {}: hour {}, season {}, levels {}, {} actors held out of the world, {} let back in, "
                         "{} redrawn to an open alternative, {} held in all",
                         why, hour, aoc::world::season_name(season), levels ? "known" : "not loaded yet", closed, opened, redrawn,
                         population_gate_closed_.size());
        return;
    }
    if (!population_gated_index_built_) {
        population_gated_actors_.clear();
        for (const auto& [actor, entry] : population_actors_)
            if (population_gates_.gates(entry.placement.id)) population_gated_actors_.insert(actor);
        population_gated_index_built_ = true;
    }
    auto& pass = pending_gate_pass_;
    pass.actors.clear();
    if (population_density_.level_dependent()) {
        pass.actors.reserve(population_actors_.size());
        for (const auto& [actor, entry] : population_actors_) {
            (void)entry;
            pass.actors.push_back(actor);
        }
    } else {
        pass.actors.reserve(population_gated_actors_.size() + population_gate_closed_.size());
        for (const uint64_t actor : population_gated_actors_) pass.actors.push_back(actor);
        for (const uint64_t actor : population_gate_closed_)
            if (!population_gated_actors_.count(actor)) pass.actors.push_back(actor);
    }
    pass.cursor = 0;
    pass.hour = hour;
    pass.season = season;
    pass.levels_storage = population_gates_levels_;
    pass.levels_known = population_gates_levels_known_;
    pass.enabled = enabled;
    pass.why = why;
    pass.closed = 0;
    pass.opened = 0;
    pass.redrawn_before = population_gate_redrawn_;
    pass.active = !pass.actors.empty();
    step_population_gates_pass();
}


/// Every combat pass: a flip of the live rate world_bosses (the poller sets it within 5 s) judges every actor at once, which holds the
/// world bosses out or lets them back in (`world_boss_held`). The world events' bosses follow in tick_dynamic_events.
/// A change to world_boss_health rescales any open, idle, full-HP `world_boss_tuned` actor and drops its views so clients reopen at the new HP.
void GameServer::tick_world_boss_switch() {
    const bool on = aoc::live_rates::world_bosses_on();
    if (on != world_bosses_on_) {
        world_bosses_on_ = on;
        spdlog::info("[Population] the world bosses are {} (live rate world_bosses)", on ? "let back in" : "held out of the world");
        apply_population_gates("world bosses", true);
    }
    if (!aoc::live_rates::take_world_boss_health_change() || !stat_design_) return;
    size_t rescaled = 0;
    for (auto& [actor, entry] : population_actors_) {
        if (!entry.placement.world_boss_tuned || entry.placement.dummy) continue;
        if (population_gate_closed_.count(actor)) continue;
        auto* npc = npc_combat_.mutable_find(actor);
        if (!npc || !npc->alive() || npc->health != npc->max_health) continue;
        const auto* fight = npc_aggro_.find(actor);
        if (fight && !fight->hate.empty()) continue;
        if (!recompute_world_boss_health(npc_stats(), &*stat_design_, entry.placement, npc, /*allow_dead=*/false))
            continue;
        drop_population_views(actor);
        ++rescaled;
    }
    if (rescaled)
        spdlog::info("[Population] rescaled {} idle world-boss actor(s) to world_boss_health={:.2f}",
                     rescaled, aoc::live_rates::factor(aoc::live_rates::Rate::WorldBossHealth));
}


/// Every 30 s: the hour moves on, and a node's level may have changed (`!nodelevel`, the level service). While a
/// sliced non-forced gate pass is in progress, advance one slice per combat tick.
void GameServer::tick_population_gates() {
    tick_world_boss_switch();
    if (pending_gate_pass_.active) step_population_gates_pass();
    const auto now = std::chrono::steady_clock::now();
    if (now < population_gates_next_) return;
    population_gates_next_ = now + std::chrono::seconds(30);
    apply_population_gates("on the tick", false);
}


/// Whether the creature `actor` has this connection's player, pet or mount on its hate map.
bool GameServer::population_hates_viewer(uint64_t actor, const std::string& client_key) const {
    const auto* fight = npc_aggro_.find(actor);
    return fight && std::any_of(fight->hate.begin(), fight->hate.end(), [&](const auto& entry) {
        return aoc::world::hate_connection(entry.first) == client_key;
    });
}


/// A carried actor is the owner's weapon, not a second creature standing at the spawn. A pull keeps the owner open on
/// hate (population_hates_viewer) while the totem, Stationary at that spawn, would close once the player is past the
/// spawn's close radius, and the client would destroy the tree still in the owner's hand
/// (AttachedCharacterService::owner_watched).
bool GameServer::carried_owner_still_watched(uint64_t actor, const ClientState& cs, const std::string& client_key) const {
    return attached_characters_.owner_watched(actor, cs.population_views, client_key);
}


void GameServer::tick_monster_population() {
    if (population_actors_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < population_next_tick_) return;
    population_next_tick_ = aoc::util::next_on_phase(now, std::chrono::milliseconds(population_tick_ms_), aoc::util::kMonsterPopulationPhase);
    // Whether any creature stands for one character alone (a quest's own spawn, quest_spawns.inl): the question each
    // creature below asks of each connection is only worth its price while one does.
    const bool strangers = quest_spawn_actors_.any_owned();
    population_list_drifted();
    for (auto& [client_key, cs] : clients_) {
        // A real player is scanned once the handshake is done. A seated bot never
        // finishes it, but its position opens the same views (bot_world_view.h).
        if (!aoc::net::population_views_due(aoc::net::SeatedConnection{
                cs.phase >= ClientState::CONNECTED, cs.world_bootstrap_complete, cs.bot,
                static_cast<bool>(cs.position_current)}))
            continue;
        int closed = 0, opened_now = 0, reopened = 0;
        // The indices whose close the client has acknowledged since the last
        // tick are free to open again; not before (PopulationChannelPool).
        // A channel back is also a new chance to run out, and to say so
        // (reclaim_channels' own job now, item 3).
        reclaim_channels(cs);
        // Let go of what the player has walked away from, before opening more.
        // The close radius is wider than the open radius on purpose: on a
        // single boundary a player standing still would open and close the same
        // monster every tick.
        // Not while the creature hates this player (or their pet or mount): it
        // chases and swings only at a target that watches it (`chase`,
        // npc_movement.inl), so a creature pulled past the radius of its own
        // placement stood frozen, unseen, with the player still on its map --
        // in combat for good, General_Rest refused (#1032). Kept open, it
        // chases or leashes as any other, and the leash lets go of the view.
        for (auto it = cs.population_views.begin(); it != cs.population_views.end();) {
            const auto entry = population_actors_.find(it->first);
            if (!it->second.opened || entry == population_actors_.end() ||
                population_within(it->first, entry->second.placement, *cs.position_current,
                    actor_open_radius_cm(entry->second.placement, population_radius_cm_) *
                    aoc::world::MonsterPopulation::kCloseRadiusScale) ||
                population_hates_viewer(it->first, client_key) ||
                carried_owner_still_watched(it->first, cs, client_key)) {
                ++it;
                continue;
            }
            const auto channel = channel_for(cs, it->first, 0);
            if (!channel || !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) { ++it; continue; }
            spdlog::debug("[Population] {} unloaded from {} actor={:#x} ch={} region={}",
                entry->second.placement.id, client_key, it->first, channel,
                entry->second.placement.region.empty() ? "-" : entry->second.placement.region);
            release_channel(cs, it->first);
            cs.population_last_closed = channel;
            cs.population_last_closed_at = std::chrono::steady_clock::now();
            cs.corpse_loot_sent.erase(it->first);
            cs.population_attach_sent.erase(it->first);
            ++closed;
            it = cs.population_views.erase(it);
        }
        // Held back while this connection's ack-history window is full
        // (world_traffic_window.h): the close loop above still ran, since a
        // relevancy close is not one of the sends this holds. Opens resume
        // next tick once the client catches up on its acks. A bot has no
        // client to catch up, so its opens are not held.
        const bool room = cs.bot || cs.world_traffic_ready(client_key);
        if (!room) continue;
        int attempted = 0;
        // Which creatures to look at: every one, in actor order, as before;
        // or (`activity.near_players_only`) only those whose placement is in
        // this connection's view and those it has a view of already, in the
        // same actor order (`population_open_candidates`) -- the same opens,
        // without a pass over the world's ~57,000 creatures every 100 ms for
        // each connection.
        const bool every_actor = !creature_ai().activity.near_players_only;
        if (!every_actor) population_open_candidates(cs, population_open_order_);
        auto every_next = population_actors_.cbegin();
        size_t pick = 0;
        for (;;) {
            const std::pair<const uint64_t, PopulationActor>* item = nullptr;
            if (every_actor) {
                if (every_next == population_actors_.cend()) break;
                item = &*every_next++;
            } else {
                if (pick >= population_open_order_.size()) break;
                item = population_open_order_[pick++];
            }
            const auto& [actor, entry] = *item;
            if (npc_observed(cs, actor)) {
                if (attached_characters_.linked(actor))
                    offer_carried_attachment(cs, client_key, actor);
                continue;
            }
            // A corpse taken away stays away until the creature stands up
            // again (mob_loot.inl) -- unless an open of it is already under
            // way here, which is finished.
            if (corpses_gone_.count(actor) && !cs.population_views.count(actor)) continue;
            // Nor one a gate holds out of the world (apply_population_gates).
            if (population_gate_closed_.count(actor)) continue;
            // A tree is held with its owner: out while the owner's gate is closed or the owner is not alive.
            if (attached_characters_.held_back(actor)) continue;
            // Nor an injured traveller a player has tended, until it is back (quest_objects.inl `quest_pawn_away`) -- unless an
            // open of it is already under way here, which is finished (a view dropped half open sends no close and leaves the
            // client holding the channel).
            if (quest_pawn_away(actor) && !cs.population_views.count(actor)) continue;
            // Nor another character's own quest creature: it is opened to its owner's connection alone
            // (world/quest_spawn_actors.h; a Helot of The Final Call is one for each character who has the set on).
            if (strangers && !quest_spawn_actors_.visible_to(cs.char_id, actor)) continue;
            // Not one standing too far to open, told from its placement where that is enough
            // (NpcCombatWorld::drifted) -- before the lookup below, which is the pass's price per creature.
            // A carried actor opens with its owner even past the spawn radius: the player pulled the owner, and the
            // tree has to be on the channel the attachment was sent on.
            const bool carried = !cs.population_views.count(actor) && carried_owner_still_watched(actor, cs, client_key);
            const double open_radius = actor_open_radius_cm(entry.placement, population_radius_cm_);
            if (!cs.population_views.count(actor) && !carried && !npc_combat_.drifted(actor) &&
                !aoc::world::within_radius(entry.placement, *cs.position_current,
                                           open_radius + aoc::world::NpcCombatWorld::kDriftCm)) continue;
            auto* npc = npc_combat_.mutable_find(actor);
            if (!npc) continue;
            // Once a partial open starts, finish it even if the player moves away.
            if (!cs.population_views.count(actor) && !carried && !aoc::world::within_radius(
                    PopulationPoint{npc->x, npc->y, npc->z}, *cs.position_current, open_radius)) continue;
            // Not while its last channel here is still closing: the client
            // has the actor bound to that channel until it processes the
            // close, and the close may yet have to be sent again. A tick or
            // two, the time an acknowledgement takes. And not at all once its
            // last channel was retired with the close unsettled: stranded
            // until the player reconnects (PopulationChannelPool).
            if (!cs.population_channels.may_open(actor)) continue;
            // A channel for this connection, reused from one it has let go
            // where possible. Running out bounds what one player holds at
            // once, not how many monsters the world has.
            const auto channel = acquire_channel(cs, actor);
            if (!channel) {
                if (!cs.population_channel_exhausted) {
                    cs.population_channel_exhausted = true;
                    spdlog::warn("[Population] {} has none of its {} channels free ({} open, {} closing, "
                                 "{} retired); not opening more until a closing one is acknowledged",
                                 client_key, aoc::net::kPopulationChannelCapacity,
                                 cs.population_channels.open(), cs.population_channels.closing(),
                                 cs.population_channels.retired());
                }
                continue;
            }
            auto& view = cs.population_views[actor];
            // One creature that cannot be opened is that creature's fault,
            // not the world's. This runs on the combat thread with nothing
            // above it to catch, and an exception out of it is
            // std::terminate: a rerolled point could take the server down
            // that way, its open refused for a health above the maximum
            // (docs/open-defects.md). The creature is skipped and the rest
            // go on, and it does not count as this tick's open, or one broken
            // creature early in the map would hold back all the others.
            try {
                // Built on an earlier tick and paused since, the snapshot
                // draws the creature where it stood then (below).
                const bool resumed = !view.fragments.empty();
                if (view.fragments.empty()) {
                    // Continuing the channel's reliable count, never restarting it
                    // (next_open_sequence says why).
                    const auto sequence = next_open_sequence(cs, channel, view.reopen);
                    // `add()` (world/npc_combat.h) sets a freshly loaded
                    // actor's z straight from its placement, uncorrected, to
                    // avoid reading the heights file for the whole population
                    // at load. The first open is the first moment anything
                    // needs to know where it really stands, so it is
                    // corrected here, lazily -- and only if nothing has moved
                    // it since (`npc->x/y` still exactly its placement's): a
                    // client walking into range of an actor already mid-chase
                    // must draw it where the chase has it, not snap it back
                    // to its placement (`aoc::world::population_rest_height_cm`,
                    // world/standing_height.h; docs/open-defects.md, "A GM
                    // goblin stands lower than the world's own").
                    // With the structures (`collision.enabled`), where its
                    // placement stands it on the floors the landscape and the
                    // structures make, out of every rock (`home_of`,
                    // `spawn_ground`, npc_movement.inl): x and y too, where
                    // the nearest floor it can stand on is beside it.
                    if (!attached_characters_.is_planted_tree(actor) &&
                        npc->x == entry.placement.x_cm && npc->y == entry.placement.y_cm) {
                        if (const auto home = home_of(*npc)) {
                            npc->x = home->x_cm;
                            npc->y = home->y_cm;
                            npc->z = home->z_cm;
                            npc_combat_.moved(npc->actor_guid);
                        }
                    }
                    // Where it stands now, which a chase may have taken it
                    // from its placement (npc_movement.inl): opened at home,
                    // it would be drawn there while its reach and its swings
                    // were measured from where it is.
                    auto standing = entry.placement;
                    standing.x_cm = npc->x;
                    standing.y_cm = npc->y;
                    standing.z_cm = npc->z;
                    standing.yaw_deg = npc_facing(*npc);
                    // Built once per (connection, actor) above, never shared
                    // across connections: an InteractableComponent names the
                    // viewing character in its FastMaps -- a trader's or
                    // vendor's (NpcInteractableCodec) and the hunting
                    // carcass's own overwrite (npc_emitter.cpp,
                    // docs/gathering-wire.md "Hunting carcass") -- so its
                    // open is this connection's own. An id that is no FGuid
                    // leaves the maps out, as CharacterGuidCodec does
                    // everywhere.
                    auto viewer = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
                    if (standing.interactable) {
                        // A trader opens in the IC variant the server is set
                        // to now (trading.inl), a vendor in the maps
                        // config/trade.json names now (vendors.inl), and both
                        // name the character this connection plays, as its
                        // state has it.
                        trader_opens_for(cs, client_key, actor, standing);
                        vendor_opens_for(cs, client_key, actor, standing);
                        harbour_opens_for(cs, client_key, actor, standing);  // harbours.inl
                        if (const auto state = character_states_.snapshot(client_key))
                            viewer = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id);
                    }
                    // The alignments a dialogue left it holding, where one has (creature_alignments.inl).
                    view.fragments = aoc::net::NpcEmitter::build_monster_open(
                        standing, entry.guids, channel, npc->health, sequence, viewer ? &*viewer : nullptr,
                        creature_alignments_.held(actor));
                }
                const bool opened = deliver_open(cs, client_key, channel, view);
                if (opened) {
                    // A retry may have completed an older snapshot. Follow it with
                    // where the creature stands now -- a chase step, a walk
                    // home, a death away from home or a respawn at home during
                    // the pause went only to connections already watching it
                    // (review of the next merge request) -- and with
                    // authoritative health/death, without healing/re-registering.
                    // The fight's own update shape (npc_movement.inl,
                    // develop's: its `fight_move` is gone in this merge).
                    if (resumed) send_npc_movement(cs, client_key, *npc, npc_facing(*npc), 0, 0, NpcMoveOptions{});
                    if (!npc->alive()) {
                        replicate_npc_health(cs, cs.addr, client_key, actor);
                        kill_npc(cs, cs.addr, client_key, actor);
                    } else {
                        respawn_npc(cs, cs.addr, client_key, actor, false);
                    }
                    if (entry.placement.interactable) trader_view_opened(cs, client_key, actor);
                    // Re-emit field-5 QuestGiverInfos when a marked quest-giver NPC enters this client's AOI
                    // after login so OnRep_QuestGiverInfos attaches the minimap/overhead marker (#1966).
                    const auto queue_giver_refresh = [&](uint64_t key) {
                        if (!key) return;
                        const auto it = cs.quests.givers.find(key);
                        if (it != cs.quests.givers.end() && it->second.mark) {
                            cs.quests.refresh_givers.insert(key);
                            cs.story_givers_dirty = true;
                        }
                    };
                    queue_giver_refresh(entry.placement.spawn_record);
                    queue_giver_refresh(entry.placement.interact_info.pop_instance);
                    ambient_creature_opened(*npc, entry.placement);
                    offer_carried_attachment(cs, client_key, actor);
                    // Replay standing visible or FX-bearing NPC effects (`CurrentEffects`) to the newly opened viewer
                    // so spawn-time visuals (e.g. `CyclopsShamanMushroom_Grow_Buff`, `CyclopsShaman_TreeActivation_VFX`)
                    // applied before this 100 ms open pass are never lost.
                    if (npc->alive() && npc->stats_guid && !npc->status.effects.empty() &&
                        npc->effect_array_key < 0x7fffffff) {
                        const auto effect_now = aoc::world::EffectClock::now();
                        std::vector<aoc::protocol::emit::EffectInstanceCodec::EffectChange> standing_effects;
                        for (const auto& on : npc->status.effects) {
                            if (!on.item || on.removed) continue;
                            if (on.expires.time_since_epoch().count() && on.expires <= effect_now) continue;
                            const auto* rec = effect_records().find_by_id(on.record);
                            if (!rec || (rec->hidden() && !rec->has_fx())) continue;
                            const double seconds = on.expires.time_since_epoch().count()
                                ? std::max(0.0, std::chrono::duration<double>(
                                      on.applied.time_since_epoch().count() ? (on.expires - on.applied)
                                                                            : (on.expires - effect_now))
                                                    .count())
                                : 0.0;
                            standing_effects.push_back({on.item, effect_entry(on, seconds)});
                        }
                        if (!standing_effects.empty()) {
                            if (npc->effect_array_key == 0) npc->effect_array_key = 1;
                            try {
                                const auto block = aoc::protocol::emit::EffectInstanceCodec::effects_delta_at(
                                    npc->stats_guid, npc->server_id, npc->randomizer, npc->effect_array_key,
                                    {}, standing_effects);
                                send_reliable_blocks(cs, cs.addr, client_key, channel, block);
                            } catch (const std::exception& ex) {
                                spdlog::warn("[Population] {} standing effects replay to {} failed: {}",
                                             entry.placement.id, client_key, ex.what());
                            }
                        }
                    }
                    cs.population_last_opened = channel;
                    cs.population_last_opened_at = std::chrono::steady_clock::now();
                    ++opened_now;
                    if (view.reopen) { ++reopened; cs.population_reopened_total += 1; }
                    spdlog::debug("[Population] {} opened to {} actor={:#x} ch={} HP={}/{} dead={} region={}",
                        entry.placement.id, client_key, actor, channel, npc->health, npc->max_health,
                        !npc->alive(), entry.placement.region.empty() ? "-" : entry.placement.region);
                } else {
                    spdlog::warn("[Population] {} to {} paused after {} fragments; retry next population tick",
                        entry.placement.id, client_key, view.next);
                }
            } catch (const std::exception& error) {
                // Error, and once per creature until it stops failing: it is
                // tried again every tick for everyone near it, and a line each
                // time would bury the log. Both classes are named, the
                // placement's and the combatant's, because the two disagreeing
                // is what the reroll left behind.
                if (population_failed_opens_.insert(actor).second)
                    spdlog::error("[Population] {} could not be opened to {} actor={:#x}: {} -- placement {} "
                                  "at {} HP, combatant {} at {}/{}; skipped, and not said again until it "
                                  "stops failing", entry.placement.id, client_key, actor, error.what(),
                                  entry.placement.archetype, entry.placement.health, npc->archetype,
                                  npc->health, npc->max_health);
                // A build that threw sent nothing, and its view goes: the
                // creature is tried again on a tick the player is near it, not
                // chased from afar as a partial open is. Its channel stays with
                // it, `acquire` handing the same one back, and stays held if
                // the player walks off -- one index, until they reconnect.
                // Passing it on would take a close to settle it first: an open
                // a reroll let go half-sent may be on it (PopulationChannelPool).
                // Once anything of this open has gone out the view stays: a
                // partial one is resumed like any paused open, and a finished
                // one is open.
                if (!view.opened && view.fragments.empty()) cs.population_views.erase(actor);
                continue;
            }
            population_failed_opens_.erase(actor);
            if (++attempted >= population_opens_per_tick_) break;
        }
        // "sent", not "loaded": these count bunches that went out. Nothing
        // here knows whether the client kept them -- a packet ack confirms
        // receipt, and the reopen bug acked every packet while discarding the
        // bunch. tools/verify_population_cycle.py answers that, from the
        // client's own log.
        if (cs.population_live && (closed || opened_now))
            send_chat_line(cs, cs.addr, client_key,
                "[pop] sent +" + std::to_string(opened_now) +
                (reopened ? " (" + std::to_string(reopened) + " came back)" : "") +
                " -" + std::to_string(closed) +
                ", " + std::to_string(cs.population_views.size()) + " open here");
    }
}


// Direct hits and effect damage used to update only the caster. Population
// health/death belongs to the world; XP and hit confirmations still belong to
// the caster. Area damage already broadcasts through the guarded send methods.
// A GM spawn on the queue path (a bot's body, or any spawn on a server
// with no world population: `spawn_for_gm`) struck by a player bot,
// which watches nothing, used to be told to the bot alone and so to
// nobody: its bar goes to whoever watches it (its spawner, `watching`), and its fall too, which
// `queue_npc_death` tells only the one who struck it. A GM's creature-class
// spawn stands in the population and goes to everyone, below.
void GameServer::publish_npc_health(ClientState& owner, const sockaddr_in& addr, const std::string& owner_key, uint64_t actor) {
    if (wagon_struck(actor)) return;   // a wagon's Health is CaravanService's (caravans.inl); no creature bar is sent for it
    if (!population_actors_.count(actor)) {
        replicate_npc_health(owner, addr, owner_key, actor);
        if (const auto* npc = owner.bot ? npc_combat().find(actor) : nullptr)
            for (auto& [key, cs] : clients_) {
                if (&cs == &owner || !watching(cs, *npc)) continue;
                replicate_npc_health(cs, cs.addr, key, actor);
                if (!npc->alive()) cs.deaths_to_send.push_back(actor);
            }
        return;
    }
    for (auto& [key, cs] : clients_)
        if (cs.phase >= ClientState::CONNECTED) replicate_npc_health(cs, cs.addr, key, actor);
}

void GameServer::queue_npc_death(ClientState& owner, uint64_t actor) {
    if (caravans_.is_wagon(actor)) return;   // a wagon's death is CaravanService's, told by `wagon_struck`: no creature death, burst or fall
    if (is_ship_hull(actor)) return;   // a ship's sinking is the boats' heartbeat's (settle_ship_hull): no creature death, burst or fall
    ground_launched_creature_at_rest(actor);
    channel_death_service_.on_target_died(actor);
    // Dying sets off what its tree casts on death (the Mycellette's Spore Explosion), around the spot it fell.
    land_npc_death_burst(actor);
    if (!population_actors_.count(actor)) { owner.deaths_to_send.push_back(actor); return; }
    // A world fact, logged once here rather than per observer: the send below
    // runs for every connection that can see it, and the panel wants the death
    // itself, not how many people were told about it.
    log_population_state(actor, "killed");
    for (auto& [key, cs] : clients_)
        if (cs.phase >= ClientState::CONNECTED && npc_observed(cs, actor)) cs.deaths_to_send.push_back(actor);
}


// The one line a death or a respawn leaves behind. Same shape as the load and
// unload lines so one reader handles all four.
void GameServer::log_population_state(uint64_t actor, const char* what) {
    const auto entry = population_actors_.find(actor);
    if (entry == population_actors_.end()) return;
    // No channel on this line: a death belongs to the world, and the channel
    // it is told on differs per connection now.
    spdlog::debug("[Population] {} {} actor={:#x} ch=0 region={}",
                  entry->second.placement.id, what, actor,
                  entry->second.placement.region.empty() ? "-" : entry->second.placement.region);
}


/// Whether a population actor's rest height may lower it onto the heights file's ground: a SnapToGround row's
/// (PopulationSnapping). Never a creature the dev API placed at a point (`dev-<n>`, game_server_dev_api.inl), which
/// stands on the floor it was placed on -- a bridge, a building's floor -- nor a GM's spawn (`gm-<n>`, `spawn_for_gm`),
/// whose height was chosen when it was placed and is never lowered (`lower` false there), nor one on its node town's
/// own landscape (`platform_ground`).
bool GameServer::population_lowers(const aoc::world::NpcPlacement& placement) {
    if (placement.id.rfind("dev-", 0) == 0 || placement.id.rfind("gm-", 0) == 0 || placement.platform_ground) return false;
    return catalogs_.population_snapping(config_.design_directory).snaps_to_ground(placement.spawn_record);
}


/// (#968) Flags every placement whose spawn row is ExactLocation (design/population-snapping.json) so its open sends
/// InteractInfo's bExactLocationSpawn, as retail does. The client puts any NPC without it back on the ground itself:
/// ANPCCharacter's tick runs a floor snap while that flag is false (protocol-ref -> protocol-ref; set from
/// UNPCSecondaryInfo+0x238 at protocol-ref). The snap traces down from 2.5 half-heights over the body's middle
/// (protocol-ref), about 3 m over the feet, 10-120 s after the open. In a market that meets the stall canopy first, so
/// Mythbreak's merchants stood on the stall roofs. Respawn alternatives too, since a respawn opens the same way.
void GameServer::apply_population_exact_location(aoc::world::MonsterPopulation& population) {
    const auto& snapping = catalogs_.population_snapping(config_.design_directory);
    size_t flagged = 0;
    const auto flag = [&](aoc::world::NpcPlacement& placement) {
        if (!placement.spawn_record || snapping.snaps_to_ground(placement.spawn_record)) return;
        placement.interact_info.exact_location_spawn = true;
        ++flagged;
    };
    for (auto& placement : population.placements) flag(placement);
    for (auto& [slot, alternatives] : population.alternatives)
        for (auto& alternative : alternatives) flag(alternative.placement);
    spdlog::info("[Population] {} placements stand at an ExactLocation spawn: their opens send bExactLocationSpawn, "
                 "so the client leaves them where they are", flagged);
    if (creature_ai().collision.enabled && world_ground().has_structures()) {
        const auto covered = aoc::world::CoveredSpawnPolicy::apply(population, world_ground());
        if (covered.flagged_placements || covered.flagged_alternatives)
            spdlog::info("[Population] Covered spawn policy: {} placements ({} alternatives) under low roofs/canopies "
                         "flagged bExactLocationSpawn", covered.flagged_placements, covered.flagged_alternatives);
    }
}


GameServer::MobSearch GameServer::search_mobs(const std::string& typed) {
    MobSearch found;
    for (const auto& [path, definition] : monster_spawns_.catalog(config_.monster_blueprints).definitions()) {
        found.entries.push_back({definition->archetype, definition->display_name, definition->class_path});
        found.definitions.push_back(definition);
    }
    found.lookup = aoc::world::find_mobs(found.entries, typed);
    return found;
}


/// The class `type` names: the catalog's own aliases first (`languid`, `Goblin_` names), then the search, which must
/// find exactly one. Nothing, with `refusal` saying why in `!mob`'s words, for none or several.
std::shared_ptr<const aoc::world::MonsterDefinition> GameServer::find_mob_class(const std::string& type, std::string& refusal) {
    std::shared_ptr<const aoc::world::MonsterDefinition> definition;
    try {
        definition = monster_spawns_.catalog(config_.monster_blueprints).find(type);
    } catch (const std::runtime_error&) {}
    if (definition) return definition;
    const auto found = search_mobs(type);
    if (const auto one = found.lookup.single()) return found.definitions[*one];
    if (found.lookup.hits.empty()) {
        std::string close;
        for (const auto index : found.lookup.suggestions)
            close += (close.empty() ? "" : ", ") + found.definitions[index]->archetype;
        refusal = "No creature called \"" + type + "\"." +
                  (close.empty() ? " Try !mobs <words>." : " Did you mean: " + close + "?");
        return nullptr;
    }
    std::string names;
    for (size_t i = 0; i < found.lookup.hits.size() && i < 8; ++i)
        names += (names.empty() ? "" : ", ") + found.definitions[found.lookup.hits[i].index]->archetype;
    refusal = std::to_string(found.lookup.hits.size()) + " classes match \"" + type + "\": " + names +
              (found.lookup.hits.size() > 8 ? ", ..." : "") + ". Name one.";
    return nullptr;
}


/// The population's slots on a typed node town's own landscape (design/population-platform-ground.json,
/// world/population_platform_ground.h): world.json's import stood them on the floor of the hole the client cuts in the
/// main landscape under the town, which it does not draw, and the node layouts' own stand at their spawner's point, some
/// under the town's ground. Only the bundled world's, once its files have joined (slots are unique across them);
/// AOC_POPULATION_PLATFORM_GROUND_OFF=1 leaves them there. Before the opens are built, so the first open stands on it.
void GameServer::apply_population_platform_ground(aoc::world::MonsterPopulation& candidate) {
    if (!config_.monster_population.empty()) return;
    const auto platform_path = config_.design_directory / "population-platform-ground.json";
    if (aoc::config::dev_settings::flag("AOC_POPULATION_PLATFORM_GROUND_OFF")) {
        spdlog::warn("[Population] AOC_POPULATION_PLATFORM_GROUND_OFF: {} is not applied; the slots in the typed node "
                     "towns stand where their files put them, world.json's on the floor of the hole under the town, "
                     "where the client draws nothing", platform_path.string());
        return;
    }
    const auto platform = aoc::world::PopulationPlatformGround::load(platform_path);
    if (platform.empty()) {
        spdlog::warn("[Population] No slots read from {} ({}): the slots in the typed node towns stand where their "
                     "files put them, world.json's on the floor of the hole under the town, where the client draws "
                     "nothing", platform_path.string(), platform.problem());
        return;
    }
    if (!platform.problem().empty())
        spdlog::warn("[Population] {} was not read whole: {}", platform_path.string(), platform.problem());
    const auto applied = platform.apply(candidate);
    spdlog::info("[Population] On the node towns' own landscape from {}: {} of its {} slots moved ({} placements, {} "
                 "respawn alternatives); {} placements of its slots stand elsewhere (their file imported since) and "
                 "keep their height; {} of its slots are not drawn or not in the files loaded",
                 platform_path.string(), applied.slots, platform.size(), applied.placements, applied.alternatives,
                 applied.stale, applied.absent);
}


/// Grounds street-level settlement citizens and guards (`LAYOUT_*`, `!town_wildlife`) onto their town's platform
/// landscape (`node_platforms().landscape`) and sends `bExactLocationSpawn` for every settlement citizen or guard
/// standing on the platform (#1037, #1018, #897): prevents street-undulation floats up to 90 cm, grounds the 14
/// `Node_Flat_A_L3_Temple` priests authored 1.20 m over the temple lawn, and keeps the client's 10-120 s 3 m-overhead
/// `SnapToGround` trace from lifting street NPCs onto trees, trellises, wicker fences, canopies or roof eaves.
void GameServer::apply_settlement_layout_npc_ground(aoc::world::MonsterPopulation& candidate) {
    if (!config_.monster_population.empty() || aoc::config::dev_settings::flag("AOC_POPULATION_PLATFORM_GROUND_OFF"))
        return;
    const auto& snapping = catalogs_.population_snapping(config_.design_directory);
    const auto applied = aoc::world::ground_settlement_layout_npcs(
        candidate, node_platforms(), [&](int64_t record) { return snapping.snaps_to_ground(record); });
    spdlog::info("[Population] Settlement layout NPC ground: {} placements ({} alternatives) grounded onto their "
                 "town's platform; {} on-platform placements ({} alternatives) flagged bExactLocationSpawn",
                 applied.grounded_placements, applied.grounded_alternatives, applied.exact_flagged_placements,
                 applied.exact_flagged_alternatives);
}


/// The population's slots on a cave's own floor (design/population-cave-ground.json, design generator;
/// docs/monster-population.md "On a cave's own floor"): the Ursine Caves' floor is a landscape of its own that neither
/// of the server's files has, so world.json's import stood 40 of its slots on what a trace from the sky meets -- the
/// hill, a mesh on it or a rock's top, 20-112 m over the cave -- and the server's placing lifts the one it left as
/// placed the same way. The table, in the platform table's shape (world/population_platform_ground.h), stands them on
/// their spawner's floor in the cave and marks them kept there (`NpcPlacement::platform_ground`). Only the bundled
/// world's; AOC_POPULATION_CAVE_GROUND_OFF=1 leaves them where world.json puts them.
void GameServer::apply_population_cave_ground(aoc::world::MonsterPopulation& candidate) {
    if (!config_.monster_population.empty()) return;
    const auto cave_path = config_.design_directory / "population-cave-ground.json";
    if (aoc::config::dev_settings::flag("AOC_POPULATION_CAVE_GROUND_OFF")) {
        spdlog::warn("[Population] AOC_POPULATION_CAVE_GROUND_OFF: {} is not applied; the Ursine Caves' slots stand "
                     "where world.json puts them, on the hill over the cave", cave_path.string());
        return;
    }
    const auto cave = aoc::world::PopulationPlatformGround::load(cave_path);
    if (cave.empty()) {
        spdlog::warn("[Population] No slots read from {} ({}): the Ursine Caves' slots stand where world.json puts "
                     "them, on the hill over the cave", cave_path.string(), cave.problem());
        return;
    }
    if (!cave.problem().empty()) spdlog::warn("[Population] {} was not read whole: {}", cave_path.string(), cave.problem());
    const auto applied = cave.apply(candidate);
    spdlog::info("[Population] On the caves' own floor from {}: {} of its {} slots moved ({} placements, {} respawn "
                 "alternatives); {} placements of its slots stand elsewhere (their file imported since) and keep their "
                 "height; {} of its slots are not drawn or not in the files loaded",
                 cave_path.string(), applied.slots, cave.size(), applied.placements, applied.alternatives, applied.stale,
                 applied.absent);
}

