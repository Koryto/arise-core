#pragma once
// The design records this server reads, loaded once and kept (docs/code-conventions.md).
//
// Nineteen catalogs, each a file under the design directory, each read the
// first time something asks for it and never again. They were sixteen
// accessors, sixteen members and sixteen flags scattered through
// `game_server.h`; they answer to nothing but a path, so they are the first
// thing to come out of it.
//
// Every accessor takes the directory rather than keeping one, so there is no
// order to get wrong between this and whoever owns the configuration. A file
// that cannot be read leaves its catalog empty and says so once -- the same
// rule the catalogs themselves follow, where a value that cannot be read is
// absent rather than zero.
//
// Four of them used to ignore that parameter and reach for a literal
// "design" directory beside the working directory, which is how the
// 2026-09-18 split came to file their records under docs/re/ as "nothing
// loads" (docs/open-defects.md). All nineteen read the directory they are
// given now (test_design_library), and all their records are deployed -- the
// seventeenth, the relationships, since 2026-09-23 (world/relationships.h),
// the eighteenth, which hit each of an ability's keys names, the same day
// (abilities/ability_hit_catalog.h), and the nineteenth, the gatherable-actor
// PID seed table, since 2026-09-25 (world/gatherable_actor_pids.h,
// docs/gathering-wire.md "Rarity").
//
// The starting areas' catalogs are read the same way, from the directory
// given, and deployed with the rest: the Summoner's pets (pet-classes.json,
// world/pet_catalog.h), the crate trade (trade-routes.json,
// world/trade_catalog.h), the dialogues, vendors, characters and story
// quests, the starting areas' player starts (starting-zones.json,
// world/starting_zones.h), the starting areas' crafting stations
// (crafting-stations.json, world/crafting_catalog.h) and their recipes
// (crafting-station-recipes.json, world/crafting_recipes.h), and their
// commission boards (commissions.json,
// world/commission_catalog.h). Those stations' recipes are not
// `crafting_recipes`, the raw export of every recipe that a node-town plot's
// stations craft from (features/crafting): the six starting places keep their
// own stations and recipes, and the plots theirs.
#include <filesystem>

#include <spdlog/spdlog.h>

#include "abilities/ability_catalog.h"
#include "abilities/ability_effect_catalog.h"
#include "abilities/ability_hit_catalog.h"
#include "abilities/ability_montage_groups.h"
#include "abilities/cast_section_catalog.h"
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/damage_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/reaction_catalog.h"
#include "abilities/redirect_catalog.h"
#include "abilities/lingering_zone_catalog.h"
#include "abilities/projectile_path_catalog.h"
#include "abilities/skill_tree_catalog.h"
#include "abilities/targeting_catalog.h"
#include "abilities/timing_catalog.h"
#include "abilities/weapon_attack_catalog.h"
#include "features/client_mod/data/list_additions.h"
#include "features/client_mod/data/recipe_cost_patches.h"
#include "features/combat/data/montage_choice_catalog.h"
#include "features/live_rates/data/design_overrides.h"
#include "world/alignment_catalog.h"
#include "world/city_node_catalog.h"
#include "world/commission_catalog.h"
#include "world/crafting_catalog.h"
#include "features/crafting/data/recipe_items.h"
#include "world/crafting_recipes.h"
#include "world/action_teleports.h"
#include "features/players/data/emote_commands.h"
#include "world/dialogue_catalog.h"
#include "world/dynamic_level.h"
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "features/deconstruction/data/deconstruction_catalog.h"
#include "world/gathering/foliage_cells.h"
#include "world/gathering/gathering.h"
#include "world/gathering/gatherable_actor_pids.h"
#include "world/gathering/hunting_interactions.h"
#include "world/leveling_types.h"
#include "world/mount_catalog.h"
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_plant_catalog.h"
#include "features/nodes/data/node_layout_catalog.h"
#include "world/npc_stats.h"
#include "world/pet_catalog.h"
#include "world/population_snapping.h"
#include "features/plots/data/plot_population_catalog.h"
#include "world/relationships.h"
#include "world/starter_npc_catalog.h"
#include "world/starting_zones.h"
#include "world/story_quest_catalog.h"
#include "features/commodity_crates/data/commodity_crate_catalog.h"
#include "world/trade_catalog.h"
#include "world/vendor_catalog.h"

namespace aoc::net {

class DesignLibrary {
public:
    // The skill trees of the design data, read once (docs/abilities.md).
    // Without them no character is given a rank, which is the state every
    // character created through the lobby used to be in.
    const aoc::abilities::SkillTreeCatalog& skill_tree_catalog(const std::filesystem::path& design);

    // The leveling catalog: every clock the game runs on, with its curve and
    // the skill points each level hands out (docs/experience-progress.md).
    const aoc::world::LevelingCatalog& leveling_catalog(const std::filesystem::path& design);

    // The gathering design-data chain -- foliage data, states, interactions
    // and reward tables -- exported live (design/gathering-records.json,
    // docs/gathering-wire.md "Design records"), replacing the hand-read
    // design/gathering-nodes.json.
    const aoc::world::GatheringCatalog& gathering_catalog(const std::filesystem::path& design);

    // The crafting recipes (design/crafting-recipes.json, docs/crafting-wire.md
    // "Recipe export"). Empty when the file cannot be read: every craft is then
    // refused as an unknown recipe. What a node-town plot's stations craft
    // from; the starting areas' stations read `crafting_station_recipes`.
    const aoc::world::CraftingRecipeCatalog& crafting_recipes(const std::filesystem::path& design);
    // The jobs a processing station queues behind the running one (design/crafting-station-defs.json queue_size).
    // Empty when the file cannot be read: a plot station's queue is then not capped.
    const aoc::world::StationQueueSizes& station_queue_sizes(const std::filesystem::path& design);
    // Which recipe an item teaches (design/recipe-items.json, design generator). Empty when the
    // file is missing: a recipe item is then consumed and teaches nothing.
    const aoc::world::RecipeItemCatalog& recipe_items(const std::filesystem::path& design);
    // What a Deconstruction Kit takes apart and gives back (design/item-deconstruction.json,
    // design generator, docs/item-deconstruction.md): the kits, the gear and the bonus
    // tables. Empty when the file is missing or cannot be read: no item is a kit and every request is refused.
    const aoc::world::DeconstructionCatalog& deconstruction(const std::filesystem::path& design);
    // The GatherableActorDef -> PlayerInteractDefinition ("PID") table --
    // design/gatherable-actor-pids.json, exported from the client's own
    // records (docs/gathering-wire.md "The IC block, decoded"). A def it
    // does not cover has no interaction to open on the wire, logged once
    // here rather than per lookup.
    const aoc::world::GatherableActorPidCatalog& gatherable_actor_pids(const std::filesystem::path& design);
    // The world foliage cells -- one `AIntrepidStateIFA` open per cell --
    // this server has a live export for (docs/gathering-wire.md
    // "AIntrepidStateIFA open").
    const aoc::world::FoliageCellCatalog& foliage_cells(const std::filesystem::path& design);

    // A harvested foliage instance's own world position
    // (design/foliage-instances.json, docs/gathering-wire.md "Ground
    // LootPile"). Missing (not yet exported) is not warned about the way an
    // empty foliage-cells.json is -- every caller already falls back to the
    // harvester's own position when a lookup misses, so a quiet, empty
    // catalog is the correct behaviour here, not a degraded one.
    const aoc::world::FoliageInstancePositionCatalog& foliage_instance_positions(const std::filesystem::path& design);

    // The stat distributions behind a mob's health, read once.
    const aoc::world::NpcStatCatalog& npc_stats(const std::filesystem::path& design);

    /// The offset curves of the dynamically levelled population rows, by the owning node's level (world/dynamic_level.h,
    /// design/dynamic-level-curves.json, docs/monster-population.md), read once. One table per server: GameServer keeps
    /// none of its own. Asked first at startup, before the receive and combat threads exist (rescale_population_levels,
    /// monster_population.inl, which asks whether or not a node's level is known), so every later ask only reads. A file
    /// that is missing or cannot be read is an empty table, said once: every row then stays at the level it rolled.
    const aoc::world::DynamicLevelTable& dynamic_levels(const std::filesystem::path& design);

    // The damage coefficients, read once (docs/abilities.md).
    const aoc::abilities::CastSectionCatalog& cast_sections(const std::filesystem::path& design);
    const aoc::abilities::MontageChoiceCatalog& montage_choices(const std::filesystem::path& design);
    // Montage slot groups for the harvest interrupt (design/ability-montage-groups.json,
    // design generator). A problem leaves the catalog not ok:
    // the caller then interrupts on any admitted ability, the older rule.
    const aoc::abilities::AbilityMontageGroupCatalog& montage_groups(const std::filesystem::path& design);

    const aoc::abilities::LingeringZoneCatalog& lingering_catalog(const std::filesystem::path& design);

    /// What the effects a hit applies actually do (docs/abilities.md).
    ///
    /// A hit does two things and this server long read only one of them:
    /// `Mage_MagmaField_LingeringHitBurning` deals no damage at all and is
    /// the whole burn half of Magma Field's description. Without this the
    /// catalog is empty and an effect-only hit does nothing, which is what it
    /// used to do everywhere.
    const aoc::abilities::EffectRecordCatalog& effect_records(const std::filesystem::path& design);
    /// The crowd-control records a lock or a snare animates by
    /// (design generator, docs/abilities.md "What makes a
    /// tripped creature fall"): what `effect_records()`'s own
    /// `crowd_control_id` names. Missing -- or effect-records.json predating
    /// `crowd_control_id` -- `triggering_crowd_control` resolves nothing for
    /// any effect and no lock's or snare's state is ever sent, which is a
    /// regression from the codec this replaced: that one keyed
    /// `Status_Tripped` by name alone and needed no file at all. This server
    /// ships both files under `design/`, so the gap is a staged directory's,
    /// not a fresh checkout's.
    const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records(const std::filesystem::path& design);

    /// The reactions and hit mods of the effect records (docs/abilities.md,
    /// "Reactions"): how a standing passive answers what happens to its
    /// owner. Read once; missing, every effect answers nothing.
    const aoc::abilities::ReactionCatalog& reactions(const std::filesystem::path& design);

    /// The damage redirect records from retail design data (Protect, Aegis, DelayPain).
    const aoc::abilities::RedirectCatalog& redirects(const std::filesystem::path& design);

    /// How each projectile flies, and what it may hit on the way.
    const aoc::abilities::ProjectilePathCatalog& projectile_paths(const std::filesystem::path& design);

    /// Which hit each of an ability's keys names, and which projectile, read
    /// out of CacheDB for every ability (design generator).
    /// What a creature's swing lands when its entry in npc-attacks.json
    /// names no hit of its own; missing, such a swing is refused and says
    /// why, and an entry that does name one is not checked against it.
    const aoc::abilities::AbilityHitCatalog& ability_hits(const std::filesystem::path& design);

    const aoc::abilities::DamageCatalog& damage_catalog(const std::filesystem::path& design);

    // The targeting records, read once (docs/abilities.md).
    const aoc::abilities::TargetingCatalog& targeting_catalog(const std::filesystem::path& design);
    // When an ability lands, read once (docs/abilities.md).
    const aoc::abilities::TimingCatalog& timing_catalog(const std::filesystem::path& design);

    // The starting alignments of every character class, read once.
    const aoc::world::AlignmentCatalog& alignment_catalog(const std::filesystem::path& design);

    // What those alignments mean: each one's relationship to every other and
    // what each relationship permits, read out of CacheDB
    // (design generator). What a creature asks before it
    // notices or swings at a player (world/relationships.h); missing, it
    // cannot tell, and fights as it did before there was an answer.
    const aoc::world::RelationshipCatalog& relationship_catalog(const std::filesystem::path& design);
    // Whether its lookup walks the asking character's alignment context
    // first (`guards.context_walk`, world/relationships.h): kept, and applied
    // to the catalog whether it is read already or read later.
    void set_relationship_context_walk(bool walk) {
        relationship_context_walk_ = walk;
        relationship_catalog_.set_context_walk(walk);
    }

    // The ability records of the design directory, read once.
    // What an ability does: its effects and their stat modifiers, exported
    // from the client's own design data (docs/abilities.md).
    const aoc::abilities::AbilityEffectCatalog& ability_effect_catalog(const std::filesystem::path& design);

    const aoc::abilities::AbilityCatalog& ability_catalog(const std::filesystem::path& design);

    // The basic attack of every weapon, read out of the item records
    // (docs/abilities.md). Without it a character keeps its class abilities
    // and simply has no basic attack.
    const aoc::abilities::WeaponAttackCatalog& weapon_attack_catalog(const std::filesystem::path& design);

    // Hunting-carcass interaction ids, read once (docs/gathering-wire.md
    // "Hunting carcass"). Missing/empty leaves every hunting
    // archetype's carcass without an InteractableComponent -- the same
    // "absent, not zero" rule the other catalogs follow.
    const aoc::world::HuntingInteractionCatalog& hunting_interactions(const std::filesystem::path& design);

    // The population instances that do not snap to the ground, read once
    // (design/population-snapping.json, world/population_snapping.h).
    // Missing leaves the catalog empty: every placement snaps, as before.
    const aoc::world::PopulationSnappingCatalog& population_snapping(const std::filesystem::path& design);

    // The mounts with an actor class, and what a worn mount cosmetic dresses
    // a summoned mount as (world/mount_catalog.h, `dress_mount`).
    const aoc::world::MountCatalog& mount_catalog(const std::filesystem::path& design);

    /// The three pets, by the effect that summons each (world/pet_catalog.h).
    const aoc::world::PetCatalog& pet_catalog(const std::filesystem::path& design);

    /// The crate trade: the Artisan Commodity Vendor and the two outposts it
    /// stands at (world/trade_catalog.h, docs/trading.md).
    const aoc::world::TradeCatalog& trade_catalog(const std::filesystem::path& design);

    /// What every commodity crate category is worth and where it is sold from
    /// (design/commodity-crates.json, features/commodity_crates/README.md).
    const aoc::commodity_crates::CommodityCrateCatalog& commodity_crates(const std::filesystem::path& design);

    /// NPC dialogues, the graph G walks (world/dialogue_catalog.h,
    /// docs/trading.md "Dialogue").
    const aoc::world::DialogueCatalog& dialogue_catalog(const std::filesystem::path& design);

    /// The action responses that move the player and where to, and the
    /// PlayerInteractionDefs whose use ends in one: a dialogue choice's
    /// "Ok." and an attendant's F (world/action_teleports.h,
    /// docs/elevators.md).
    const aoc::world::ActionTeleportCatalog& action_teleports(const std::filesystem::path& design);

    /// The emote words and the ability each plays (features/players/data/emote_commands.h, docs/emotes.md).
    const aoc::players::EmoteCommands& emote_commands(const std::filesystem::path& design);

    /// The characters of the two starting areas: their names, looks, voices,
    /// ICDs and dialogues (world/starter_npc_catalog.h,
    /// docs/starter-quests.md).
    const aoc::world::StarterNpcCatalog& starter_npc_catalog(const std::filesystem::path& design);

    /// The starting areas' story quests: the zones' grants, the quests, their
    /// objectives and actions, who offers them and the reward tables they
    /// name (world/story_quest_catalog.h, docs/starter-quests.md "Story
    /// quests").
    const aoc::world::StoryQuestCatalog& story_quest_catalog(const std::filesystem::path& design);

    /// Where a new character begins: the two starting areas' player starts, by the area the character creator
    /// picked (world/starting_zones.h, design/starting-zones.json, docs/starter-quests.md "Where a character
    /// begins"). Asked on two threads that do not overlap: at startup, before the receive and combat threads
    /// exist, by warm_ground_near_starts (npc_movement.inl; only with collision on), and by a login, under
    /// GameServer's client_mu_ (game_server.cpp, saved_character_position), which is the first ask when collision
    /// is off. A file that cannot be read is an empty catalog, said once: every character then begins at the
    /// configured spawn.
    const aoc::world::StartingZoneCatalog& starting_zones(const std::filesystem::path& design);

    /// The reagent and equipment vendors of the six starting areas: their
    /// ICDs, stock and prices, and what they pay for an item
    /// (world/vendor_catalog.h, docs/trading.md "Vendors").
    const aoc::world::VendorCatalog& vendor_catalog(const std::filesystem::path& design);

    /// The starting areas' T1 processing and crafting stations
    /// (world/crafting_catalog.h, docs/crafting.md C1).
    const aoc::world::CraftingCatalog& crafting_catalog(const std::filesystem::path& design);

    /// The recipes those stations list, what a 943 there takes and makes
    /// (world/crafting_recipes.h, docs/crafting.md C2):
    /// design/crafting-station-recipes.json, schema "crafting-recipes/1".
    /// Not `crafting_recipes` above, which a node-town plot's stations read.
    const aoc::world::CraftingRecipes& crafting_station_recipes(const std::filesystem::path& design);

    /// The commission boards and turn-in boxes of the six starting areas and
    /// what each board offers (world/commission_catalog.h, docs/crafting.md
    /// C5).
    const aoc::world::CommissionCatalog& commission_catalog(const std::filesystem::path& design);

    // Every node/metropolis/citizen-node placement in the world, read once
    // (protocol notes). Without it the native GameState open has no
    // keys to build the node table from.
    const aoc::world::CityNodeCatalog& city_nodes(const std::filesystem::path& design);

    // A node's buildings and Landscape_Platforms level instance
    // (features/nodes/data/node_layout_catalog.h, docs/node-layout-wire.md): eleven files its
    // own `load` reads, all in AOC_DESIGN_RECORDS -- three of them, resource-costs.json/
    // commodity-defs.json/biome-recipe-modifications.json, tolerantly (missing, they just mean
    // no building costs or biome preference, protocol notes "Costs";
    // every one of the other eight missing still fails this whole load, and
    // then NodeLayoutReplicators opens every node with an empty item list).
    const aoc::world::NodeLayoutCatalog& node_layouts(const std::filesystem::path& design);
    // A plot's stations/boards/NPCs (features/plots/data/plot_population_catalog.h,
    // docs/plot-actors.md): design/plot-populations.json, tolerant -- missing
    // is one warning and an empty catalog, every plot then spawns nothing.
    const aoc::world::PlotPopulationCatalog& plot_populations(const std::filesystem::path& design);
    // The 244 freehold estates of Verra_World_Master (features/freeholds/data/freehold_estate_catalog.h, docs/freeholds.md):
    // design/freehold-estates.json, tolerant -- missing or unreadable is one warning and an empty catalog, and no estate
    // is then known.
    const aoc::freeholds::FreeholdEstateCatalog& freehold_estates(const std::filesystem::path& design);
    // The freehold's 37 Rooting Balls and what each plants (features/freeholds/data/freehold_plant_catalog.h, docs/freeholds.md,
    // "Planting"): design/freehold-plantables.json, tolerant -- missing or unreadable is one warning and an empty catalog, and no
    // Rooting Ball is then known.
    const aoc::freeholds::FreeholdPlantCatalog& freehold_plantables(const std::filesystem::path& design);
    // The lists the Arise client mod appends to in the client's memory, the `lists:` pages (#219; features/client_mod/data/list_additions.h,
    // docs/mod-protocol.md): design/client-list-additions.json, built on the first call. What it adds is the server's own: a recipe of
    // crafting_recipes (one it does not hold is left out and logged) and, for a vendor's list, the listings that the first VendorDef of
    // vendor_catalog holding the inventory sells. Tolerant -- missing is an empty set, and a refused file is one warning and an empty set:
    // the mod is then answered `lists:0 0`.
    const aoc::client_mod::ListAdditions& list_additions(const std::filesystem::path& design);
    // Server-owned null-item general cost substitutions applied to `crafting_recipes` and served over the mod channel's
    // `rcosts:` pages (config/recipe-cost-patches.json, features/client_mod/data/recipe_cost_patches.h, docs/mod-protocol.md;
    // #2046(b)). Loaded and applied atomically with `crafting_recipes()` so StationCraft and the client mod always agree:
    // if the file is missing, empty, or refused against item-definitions.json / crafting-recipes.json, retail costs stay
    // untouched and `rcosts:0` answers `rcosts:0 0`.
    const aoc::client_mod::RecipeCostPatches& recipe_cost_patches(const std::filesystem::path& design);
    // Optional explicit config path for `recipe-cost-patches.json` (set before the first crafting_recipes() or
    // recipe_cost_patches() call; empty resolves config/recipe-cost-patches.json through aoc::util::resolve_config_file).
    void set_recipe_cost_patches_path(std::filesystem::path path) { recipe_cost_patches_path_ = std::move(path); }

    /// The operator's design overrides (features/live_rates/data/design_overrides.h, world.design_overrides): `wanted`, the set the
    /// poller published (take_design_overrides), patched in place into the ability, damage and effect catalogs, and into `loot` and
    /// `stats`, the creature-loot and stat data copies a kill rolls (GameServer::loot_override_copies; null when there are none),
    /// restoring the retail value of a row that is gone. The caller is the game thread with `client_mu_` held: that lock is the one every
    /// reader of these catalogs holds (GameServer::reap_idle_connections). True when it changed a row (an effect's duration may be among
    /// them: the caller drops what it copied from the effect records).
    bool apply_design_overrides(const std::filesystem::path& design, const std::vector<aoc::live_rates::DesignOverride>& wanted,
                                aoc::items::RewardTableCatalog* loot, aoc::stats::StatDesignData* stats);

private:
    aoc::live_rates::DesignOverrides design_overrides_;
    aoc::abilities::SkillTreeCatalog skill_tree_catalog_;
    aoc::world::LevelingCatalog leveling_catalog_;
    aoc::world::NpcStatCatalog npc_stats_;
    aoc::world::DynamicLevelTable dynamic_levels_;
    aoc::abilities::CastSectionCatalog cast_section_catalog_;
    aoc::abilities::MontageChoiceCatalog montage_choice_catalog_;
    bool montage_choice_catalog_loaded_ = false;
    aoc::abilities::AbilityMontageGroupCatalog montage_groups_;
    bool montage_groups_loaded_ = false;
    aoc::abilities::LingeringZoneCatalog lingering_catalog_;
    aoc::abilities::EffectRecordCatalog effect_records_;
    aoc::abilities::CrowdControlRecordCatalog crowd_control_records_;
    aoc::abilities::ReactionCatalog reactions_;
    aoc::abilities::RedirectCatalog redirects_;
    aoc::abilities::ProjectilePathCatalog projectile_paths_;
    aoc::abilities::AbilityHitCatalog ability_hits_;
    aoc::abilities::DamageCatalog damage_catalog_;
    aoc::abilities::TargetingCatalog targeting_catalog_;
    aoc::abilities::TimingCatalog timing_catalog_;
    aoc::world::AlignmentCatalog alignment_catalog_;
    aoc::world::RelationshipCatalog relationship_catalog_;
    aoc::abilities::AbilityEffectCatalog ability_effect_catalog_;
    aoc::abilities::AbilityCatalog ability_catalog_;
    aoc::abilities::WeaponAttackCatalog weapon_attack_catalog_;
    aoc::world::MountCatalog mount_catalog_;
    aoc::world::PetCatalog pet_catalog_;
    aoc::world::TradeCatalog trade_catalog_;
    aoc::commodity_crates::CommodityCrateCatalog commodity_crate_catalog_;
    bool commodity_crate_catalog_loaded_ = false;
    aoc::world::DialogueCatalog dialogue_catalog_;
    aoc::world::ActionTeleportCatalog action_teleports_;
    aoc::players::EmoteCommands emote_commands_;
    aoc::world::VendorCatalog vendor_catalog_;
    aoc::world::StarterNpcCatalog starter_npc_catalog_;
    aoc::world::StoryQuestCatalog story_quest_catalog_;
    aoc::world::StartingZoneCatalog starting_zones_;
    aoc::world::CraftingCatalog crafting_catalog_;
    aoc::world::CraftingRecipes crafting_station_recipes_;
    aoc::world::CommissionCatalog commission_catalog_;
    aoc::world::CityNodeCatalog city_node_catalog_;
    aoc::world::NodeLayoutCatalog node_layout_catalog_;
    aoc::world::PlotPopulationCatalog plot_population_catalog_;
    aoc::freeholds::FreeholdEstateCatalog freehold_estate_catalog_;
    aoc::freeholds::FreeholdPlantCatalog freehold_plant_catalog_;
    aoc::client_mod::ListAdditions list_additions_;
    aoc::client_mod::RecipeCostPatches recipe_cost_patches_;
    std::filesystem::path recipe_cost_patches_path_;
    aoc::world::GatheringCatalog gathering_catalog_;
    aoc::world::CraftingRecipeCatalog crafting_recipes_;
    aoc::world::StationQueueSizes station_queue_sizes_;
    aoc::world::RecipeItemCatalog recipe_items_;
    aoc::world::DeconstructionCatalog deconstruction_;
    aoc::world::GatherableActorPidCatalog gatherable_actor_pids_;
    aoc::world::FoliageCellCatalog foliage_cells_;
    aoc::world::FoliageInstancePositionCatalog foliage_instance_positions_;
    aoc::world::HuntingInteractionCatalog hunting_interactions_;
    aoc::world::PopulationSnappingCatalog population_snapping_;

    bool skill_tree_catalog_loaded_ = false;
    bool leveling_catalog_loaded_ = false;
    bool gathering_catalog_loaded_ = false;
    bool crafting_recipes_loaded_ = false;
    bool station_queue_sizes_loaded_ = false;
    bool recipe_items_loaded_ = false;
    bool deconstruction_loaded_ = false;
    bool gatherable_actor_pids_loaded_ = false;
    bool foliage_cells_loaded_ = false;
    bool foliage_instance_positions_loaded_ = false;
    bool hunting_interactions_loaded_ = false;
    bool population_snapping_loaded_ = false;
    bool npc_stats_loaded_ = false;
    bool dynamic_levels_loaded_ = false;
    bool cast_section_catalog_loaded_ = false;
    bool lingering_catalog_loaded_ = false;
    bool effect_records_loaded_ = false;
    bool crowd_control_records_loaded_ = false;
    bool reactions_loaded_ = false;
    bool redirects_loaded_ = false;
    bool projectile_paths_loaded_ = false;
    bool ability_hits_loaded_ = false;
    bool damage_catalog_loaded_ = false;
    bool targeting_catalog_loaded_ = false;
    bool timing_catalog_loaded_ = false;
    bool alignment_catalog_loaded_ = false;
    bool relationship_catalog_loaded_ = false;
    bool relationship_context_walk_ = true;
    bool ability_effect_catalog_loaded_ = false;
    bool ability_catalog_loaded_ = false;
    bool weapon_attack_catalog_loaded_ = false;
    bool mount_catalog_loaded_ = false;
    bool pet_catalog_loaded_ = false;
    bool trade_catalog_loaded_ = false;
    bool dialogue_catalog_loaded_ = false;
    bool action_teleports_loaded_ = false;
    bool emote_commands_loaded_ = false;
    bool vendor_catalog_loaded_ = false;
    bool starter_npc_catalog_loaded_ = false;
    bool story_quest_catalog_loaded_ = false;
    bool starting_zones_loaded_ = false;
    bool crafting_catalog_loaded_ = false;
    bool crafting_station_recipes_loaded_ = false;
    bool commission_catalog_loaded_ = false;
    bool city_node_catalog_loaded_ = false;
    bool node_layout_catalog_loaded_ = false;
    bool plot_population_catalog_loaded_ = false;
    bool freehold_estate_catalog_loaded_ = false;
    bool freehold_plant_catalog_loaded_ = false;
    bool list_additions_loaded_ = false;
};
}
