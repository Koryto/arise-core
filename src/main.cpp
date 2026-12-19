/// ============================================================================
/// AOC Server Emulator - Main Entry Point
/// ============================================================================
///
/// Emulates the Intrepid Studios backend services for Ashes of Creation.
/// Implements AuthService and LauncherService via gRPC, with optional TLS.
///
/// Usage:
///   aoc-server-emu [OPTIONS]
///
/// Options:
///   --port PORT              gRPC listen port (default: 443)
///   --game-ip IP             Game server IP to return to client (default: 127.0.0.1)
///   --game-port PORT         Game server port (default: 7229)
///   --tls-cert FILE          TLS certificate PEM file
///   --tls-key FILE           TLS private key PEM file
///   --no-tls                 Disable TLS (use insecure channel)
///   --branch-id ID           Game branch ID (default: main)
///   --log-level LEVEL        Log level: trace/debug/info/warn/error (default: info)
///

#include <grpcpp/grpcpp.h>
#include <grpcpp/ext/proto_server_reflection_plugin.h>
#include <grpcpp/support/server_interceptor.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/basic_file_sink.h>
#include "features/gm_tools/data/log_feed.h"
#ifdef _WIN32
#  include <io.h>
#else
#  include <unistd.h>
#endif
#include <CLI/CLI.hpp>

#include <fstream>
#include <string>
#include <memory>
#include <vector>
#include <csignal>
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <filesystem>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

// ─── gRPC interceptor to log ALL incoming requests ──────────────────────────

class LoggingInterceptor : public grpc::experimental::Interceptor {
public:
    explicit LoggingInterceptor(grpc::experimental::ServerRpcInfo* info) {
        if (info) {
            spdlog::info("[gRPC] >>> Incoming RPC: {}", info->method());
        }
    }

    void Intercept(grpc::experimental::InterceptorBatchMethods* methods) override {
        methods->Proceed();
    }
};

class LoggingInterceptorFactory
    : public grpc::experimental::ServerInterceptorFactoryInterface {
public:
    grpc::experimental::Interceptor* CreateServerInterceptor(
        grpc::experimental::ServerRpcInfo* info) override {
        return new LoggingInterceptor(info);
    }
};

#include "util/proxy_logger.h"
#include "util/runtime_paths.h"
#include "abilities/volley_footprint.h"
#include "abilities/volume_sweep.h"
#include "features/caravans/data/node_turn_in.h"
#include "features/combat/data/unit_cast_target_rule.h"
#include "features/dynamic_events/harbinger/harbinger_actors.h"
#include "features/dynamic_events/harbinger/harbinger_rules.h"
#include "features/pvp/data/pvp_rules.h"
#include "world/pet_automation.h"
#include "world/threat_rules.h"
#include "net/npc/npc_roster_file.h"
#include "protocol/actors/npc_templates.h"
#include "storage/postgres/schema.h"
#include "services/auth/auth_service.h"
#include "services/launcher/launcher_service.h"
#include "services/xclient/xclient_service.h"
#include "config/dev_settings.h"
#include "config/quiet_log_tags.h"
#include "config/server_log.h"
#include "features/metrics/net/log_count_sink.h"
#include "features/metrics/net/metrics_endpoint.h"
#include "features/bug_reports/net/bug_report_ingest.h"
#include "features/bug_reports/net/bug_report_inbox.h"
#include "features/live_rates/storage/live_rates_poller.h"
#include "features/tunnel/net/tunnel_seam.h"
#include "net/connection/udp_tunnel.h"
#include "net/game_server/game_server_control.h"

namespace fs = std::filesystem;

// ─── Globals for signal handling ────────────────────────────────────────────

static std::unique_ptr<grpc::Server> g_server;
static std::atomic<bool> g_shutdown_requested{false};
static std::atomic<int>  g_shutdown_signal{0};
/// The process exit code: 0, or 75 after a scheduled `!restart` (features/operations/net/restart_schedule.h).
static std::atomic<int>  g_exit_code{0};

/// Async-signal-safe: sets a flag and returns, nothing more.
///
/// The previous version called spdlog::info (locks a mutex and allocates) and
/// grpc::Server::Shutdown (takes an absl::Mutex) straight from the handler.
/// Neither is async-signal-safe.  On glibc + abseil that aborts every single
/// Ctrl+C with "detected illegal recursion into Mutex code" and dumps core; on
/// Windows it is the same undefined behaviour, it just happens not to trap.
/// The actual shutdown runs on the watcher thread started in main().
/// How long a shutdown waits for open RPCs before cancelling them.
static constexpr std::chrono::seconds kShutdownGrace{5};

static void signal_handler(int signum) {
    g_shutdown_signal.store(signum, std::memory_order_relaxed);
    g_shutdown_requested.store(true, std::memory_order_relaxed);
}

// ─── TLS helpers ────────────────────────────────────────────────────────────

static std::string read_file_contents(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Cannot open file: " + path);
    }
    return std::string(std::istreambuf_iterator<char>(file),
                       std::istreambuf_iterator<char>());
}

/// Generate a self-signed certificate using OpenSSL CLI (if available)
static bool generate_self_signed_cert(const std::string& cert_path,
                                       const std::string& key_path) {
    spdlog::info("Generating self-signed TLS certificate...");

    // subjectAltName is not optional.  gRPC's TLS is BoringSSL, which checks the
    // hostname against SAN only and does NOT fall back to CN -- a CN=localhost
    // cert with no SAN fails verification even when the client trusts it as a
    // root.  The AoC client's XClient channel is exactly such a peer: it opens
    // the TCP connection, receives this certificate and closes without sending
    // Finished, then reports IcsStatusCodeErrorFatal_NoConnection.
    std::string cmd = "openssl req -x509 -newkey rsa:2048 -keyout \"" + key_path
                    + "\" -out \"" + cert_path
                    + "\" -days 365 -nodes -subj \"/CN=localhost/O=AoC-Emu\""
                    + " -addext \"subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1\""
                    + " 2>&1";

    int ret = std::system(cmd.c_str());
    if (ret != 0) {
        spdlog::error("Failed to generate self-signed certificate. "
                      "Make sure OpenSSL is installed and in PATH.");
        return false;
    }

    spdlog::info("Certificate generated: {} / {}", cert_path, key_path);
    return true;
}

// ─── Design data ────────────────────────────────────────────────────────────

/// The design records the server reads at runtime, exported from the client
/// into design/ and copied beside the binary by the build
/// (docs/design-data-deployment.md). A missing file is not fatal — the server
/// then runs on the starter catalog and the class rule table — but it silently
/// shrinks what the server can do, so every one of them is named at startup.
///
/// The list is the build's own, `AOC_DESIGN_RECORDS` in CMakeLists.txt, in
/// the same order. It had fallen to thirteen of the build's twenty-eight, so
/// "(complete)" could be printed over a directory with no effect records, no
/// montage paths and no weapon attacks in it; tools/test_design_records.py
/// now fails when the two differ.
static void report_design_directory(const fs::path& directory) {
    static constexpr const char* kRecords[] = {
        "starting-equipment.json",     "starting-item-definitions.json", "item-definitions.json",
        // Which items are quest items (items/design_catalogs.h). Missing,
        // nothing is one: every new quest item lands in the backpack, not the
        // Quest Items tab, and the login's sort is off -- what the quest
        // storage already holds stays there, where no move takes it out
        // (EquipmentService::apply_move), until a start with the file. The
        // server logs `NO QUEST ITEMS` when it loads the item catalogs.
        "quest-items.json",
        // Which items the record says are not tradeable (items/design_catalogs.h). Missing, nothing is refused for being
        // untradeable: the trade settle lets all of them through. The server logs `NO UNTRADEABLE ITEMS` when it loads
        // the item catalogs.
        "untradeable-items.json",
        // Which items no vendor buys (items/design_catalogs.h). Missing, vendors buy every item with a sell value; the
        // server logs `NO UNVENDORABLE ITEMS`.
        "unvendorable-items.json",
        // Each item's EInventoryFilterType, which the GM item directory groups by (gm_items). Missing, every item is All.
        "item-inventory-filters.json",
        // Which items go to the worn resource bags (ItemDefinition::is_resource). Missing, only Item.Resource type tags do.
        "item-resource-tags.json",
        // FItemRecord.EquippedEffects, including the crate icon's rarity gate.
        "item-equipped-effects.json",
        "stat-definitions.json",       "stat-initializers.json",         "stat-equations.json",
        "stat-curves.json",            "stat-formulas.json",             "npc-stat-distributions.json",
        "ability-damage.json",         "ability-targeting.json",         "ability-timing.json",
        "ability-aim.json",
        "ability-gates.json",          "ability-definitions.json",       "lingering-zones.json",
        "effect-records.json",
        "cleric-combat-settings.json",  "cleric-target-bodies.json",
        "effect-reactions.json",        "redirect-records.json",
        "projectile-trajectories.json",
        "targeting-volumes.json",      "projectile-records.json",        "projectile-speeds.json",
        "ability-cast-sections.json",
        // Every variant of the abilities' anim branches and their conditional
        // branches (abilities/anim_branch_catalog.h). Missing, a branch the
        // server picks itself always plays its first variant: no Climactic
        // Whirlwind's final swing.
        "ability-branches.json",
        "skill-trees.json",
        // Auto-granted nodes the tree walk never places. The catalog merges
        // this beside skill-trees.json. Missing, the thirteen level-10
        // passives are never granted.
        "unplaced-auto-grants.json",
        "leveling-types.json",
        // The five certification tiers every profession's entry holds
        // (world/leveling_types.h). Missing, no profession is certified at
        // login, and the client refuses a harvest or a craft that asks for
        // one (Requires Novice ... Certification).
        "profession-certifications.json",
        // The professions' level curves (world/leveling_types.h,
        // docs/crafting.md C4). Missing, every profession stays at level 1
        // and its XP is not capped at the certification.
        "profession-level-curves.json",
        "ability-montage-paths.json",  "ability-montage-choices.json",  "ability-montage-groups.json",
        "npc-appearances.json",  "population-gates.json",  "population-alignment-overrides.json",  "npc-body-looks.json",
        // The SpawnNPC records and the effects that list them (features/creature_adds). Missing, no effect stands a creature.
        "spawn-npcs.json",
        // The hidden passives a stat grants (net/character/stat_granted_effects.h). Missing, no stat grants one.
        "stat-granted-effects.json",
        // Each population asset's own modular record (world/npc_appearance_catalog.h, asset_appearance). Missing, an
        // NPC wears its class's record, and a slot's other alternative the look of its neighbour's starter row
        // (dress_starter_npc), as before the file.
        "population-appearance-overrides.json",
        // develop's gathering, and its plot stations' recipes: the 4,274 raw
        // recipe records (features/crafting/data/crafting_recipe_catalog.h).
        // The starting places' stations read theirs from
        // crafting-station-recipes.json, below.
        "gathering-records.json",      "set-bonuses.json",      "crafting-recipes.json",      "foliage-cells.json",             "foliage-instances.json",
        // The seasonal rate a depleted foliage instance regrows at (world/gathering/gathering.h). Missing, every
        // species regrows at multiplier 1.
        "foliage-dynamic-defs.json",
        "hunting-interactions.json",
        // Which population instances do not snap to the ground (missing, every placement is lowered onto the heights
        // file), and the slots stood on the node towns' own landscape (world/population_platform_ground.h) and on a
        // cave's own floor (design/population-cave-ground.json, the same reader).
        "population-snapping.json", "population-platform-ground.json", "population-cave-ground.json",
        // GatherableActorDef -> PlayerInteractDefinition for the 339 defs
        // that have one, exported live (docs/gathering-wire.md, the IC block
        // section). Missing, no gatherable actor can open a wire interaction.
        "gatherable-actor-pids.json",
        "weapon-attack-abilities.json",
        "mount-classes.json",
        // What a worn mount cosmetic dresses a summoned mount as. Missing,
        // every mount summons plain whatever is worn.
        "mount-cosmetics.json",
        // The two the 2026-09-18 split left under docs/re/: without them a
        // character logged in with no alignments and no ability that changed
        // a stat (fix/deploy-effects-and-alignments).
        "character-alignments.json",  "ability-effects.json",
        // What the alignments mean. Missing, a creature cannot tell a player
        // it may harm from one it may not, and fights everyone as before.
        "character-relationships.json",
        // Which hit each of an ability's keys names. Missing, a creature
        // whose entry in npc-attacks.json names no hit of its own does not
        // swing, and says why.
        "ability-hits.json",
        // Which abilities each creature class's StateTree uses. Missing, only
        // the classes npc-attacks.json names fight.
        "npc-rotations.json",
        // Each class's StateTree combat plan and the aggro level curve.
        // Missing, every creature keeps the legacy rotation, chase and leash.
        "creature-ai-records.json",
        // What each population row and class does out of combat. Missing, every creature stands.
        "population-ambient.json",
        // Which abilities ask line of sight when they are used. Missing, a
        // creature's use asks none (its option gates and hits still may).
        "ability-los.json",
        // Which way each placed creature faces and its set's level range.
        // Missing, every creature faces yaw 0 as world.json writes it.
        "population-placements.json",
        // Every node/metropolis/citizen-node placement in the world. Missing,
        // the native GameState open ships no node table at all.
        "city-nodes.json",
        // Which nodes border which on the ZOI map (design generator; protocol notes
        // "Vassalship"). Missing, the vassalship stays off.
        "node-adjacency.json",
        // What every commodity crate category is worth and the economic region of each node
        // (src/features/commodity_crates/README.md). Missing, no crate can be sold.
        "commodity-crates.json",
        // What a crate broken open with a crowbar holds (src/features/commodity_crates/data/crate_loot.h).
        // Missing, no crate can be broken open.
        "crate-loot.json",
        // The collision component under another player's pawn, which its open and updates name as its floor
        // (tools/pak --landscape-floor). Missing, other players are opened without a floor and hover.
        "landscape-floor.json",
        // Stage 2 of rare gatherable spawns: the spawner records and the
        // ZOI/species tag layers GatherableSpawnIndex builds its placement
        // masks from. Missing, the spawn worker's own index is empty and no
        // rare ever spawns.
        "gatherable-spawners.json", "gatherable-spawn-tags.json",
        // What a lock or a snare's own crowd-control record says: its flags,
        // which montage slot it animates and how strong a snare is. Missing,
        // a creature's own CrowdControlState never sends: no fall, no stun,
        // no snare (see docs/abilities.md on what makes a tripped creature
        // fall).
        "crowd-control-records.json",
        // Which of the General class's eleven actives retail's own grant
        // table names. Missing, every General active is sent, as before the
        // grant table was read.
        "ability-grants.json",
        // Who may cancel a running use, and where a cast is consumed.
        // Missing, a dodge cancels no cast: it lands, costs and cools down.
        "ability-cancels.json",
        // The weapon combos' AnimCancel windows (WeaponComboCancel) and each
        // window's ignore rules. Missing, no swing has a cancel window: a
        // skill pressed during a combo waits for the swing's montage.
        "weapon-combo-anim-cancel.json",
        // A node's buildings and its Landscape_Platforms level instance:
        // the layout, asset-set, asset-set-definition, building-asset-set,
        // ZOI and expansion tables (docs/node-layout-wire.md). Missing,
        // NodeLayoutCatalog fails to load and no node's own buildings or
        // level instance can ever be sent.
        "node-layouts.json", "node-asset-sets.json", "node-asset-definitions.json",
        "building-node-asset-sets.json", "zois.json", "expansions.json",
        // The foliage those layouts' props plant (design generator, docs/gathering-wire.md
        // "Node-layout foliage"). Missing, none of a settlement's centre foliage is gatherable.
        "node-foliage.json",
        // A plot's design-default building and a building's own asset set.
        // Both already existed but nothing in the build read either until
        // NodeLayoutCatalog did. Missing, like any file above, the catalog
        // fails to load: no buildings, and no level instance either.
        "buildings.json", "service-building-plots.json",
        // A service building's purchase cost and the CommodityDef a node's
        // Commodities map is keyed by, both read out of CacheDB by
        // design generator node-costs, and which buildings' benches list a
        // biome's own recipes (design generator).
        // Read by NodeLayoutCatalog::load() (features/nodes/data/node_layout_catalog.cpp,
        // protocol notes, Buildings tab) -- unlike every record above, missing any one
        // is NOT fatal to the whole catalog: it just stays empty (one warning each), so a 751 purchase
        // refuses for lack of a resolvable cost, 256 lists no commodities and `!nodebuild ... stations`
        // keeps the plots' own order, but every other node still gets its buildings and ground.
        "resource-costs.json", "commodity-defs.json", "biome-recipe-modifications.json",
        // A plot's service NPC, crafting/processing station and commission
        // board spawns: BuildingLevelSpawn to PopulationSet to
        // PopulationInstance to AssetSet chain, trimmed by
        // design generator. Missing,
        // PlotPopulationCatalog::load() warns once and stays empty: an
        // operational plot spawns no actor at all.
        "plot-populations.json",
        // Each plot population set's own FilteringOverrideRecord: the node
        // levels, nodes and node types it stands at
        // (design generator, docs/plot-actors.md "Stage
        // gates"). Missing, PlotPopulationCatalog::load() warns once and every
        // set stands at every level.
        "plot-population-gates.json",
        // Where a typed node's ground-snapped commission boards and drop
        // boxes stand: their node platform's landscape plus the root's
        // half-height (design generator, docs/plot-actors.md
        // "Node boards: heights"). Missing, PlotPopulationCatalog::load()
        // warns once and they stand at their authored height.
        "plot-population-ground.json",
        // A node's tax table (design generator, docs/node-taxes.md). Missing, NodeTaxTable::load() throws.
        "node-tax-tags.json",
        // What a node's Storage Clerk offers (design generator, docs/warehouse.md). Missing, WarehouseCatalog::load() throws and the clerk is off.
        "warehouses.json",
        // What a node's Guild Storage Clerk keeps for a guild (design generator, docs/guilds.md, section Guild storage). Missing, GuildStorageCatalog::load() throws and the clerk is off.
        "guild-storage.json",
        // The mayor's Commissions tab (design generator, docs/mayor-commissions.md). Missing, MayorCommissionCatalog::load() throws.
        "mayor-commissions.json",
        // What a finished mayoral commission gives its node (design generator, docs/mayor-commissions.md). Missing, a finished commission gives its node no boon.
        "mayor-node-rewards.json",
        // What each building and expansion gives its node while it stands: node points, ZOI boons, stockpile commodities
        // (design generator, docs/settlement-building-boons.md). Missing, no building gives anything.
        "building-node-mods.json",
        // Node relics: the 26 FRelicRecord definitions and their stored/active rewards (world/node_relic_catalog.h).
        "node-relics.json",
        // Mayoral elections (design generator, docs/mayor-elections.md). Missing, the elections are off.
        "mayor-elections.json",
        // What a mayor may order (design generator, docs/buy-orders.md). Missing, BuyOrderCatalog::load() throws and the buy orders stay off.
        "buy-order-commodities.json",
        // The Summoner's three pets: the actor each Pet.Summon effect puts
        // into the world (world/pet_catalog.h). Missing, a summon's effect
        // stands on the character and no pet appears.
        "pet-classes.json",
        // The crate trade: the Artisan Commodity Vendor and its two outposts
        // (world/trade_catalog.h). Missing, the traders open no store.
        "trade-routes.json",
        // NPC dialogues, what G opens (world/dialogue_catalog.h). Missing,
        // G on a trader opens nothing.
        "dialogues.json",
        // The action responses that move the player and where to
        // (world/action_teleports.h, docs/elevators.md). Missing, neither
        // Elevator Attendant moves anybody.
        "action-teleports.json",
        // The action responses that play an ability (world/play_ability_responses.h, docs/memorial-site-prayer.md).
        // Missing, the Memorial Site's prayer blesses nobody.
        "play-ability-responses.json",
        // The emote words (features/players/data/emote_commands.h,
        // docs/emotes.md). Missing, /wave and the rest play nothing.
        "emotes.json",
        // The starting areas' reagent and equipment vendors
        // (world/vendor_catalog.h). Missing, they open no store.
        "vendors.json",
        // The ten harbours: NPCs, ICDs, stores, stations and the harbour crate
        // trade (world/harbour_catalog.h, docs/harbours.md). Missing, no
        // harbour stands.
        "harbours.json",
        // The node-level gates of the node layouts' own population
        // (config/monsters/populations/node-layouts.json, docs/monster-population.md
        // "Node layouts' own population"). Missing, that population is not stood.
        "node-layout-gates.json",
        // The nine node-level offset curves (world/dynamic_level.h,
        // docs/monster-population.md "Dynamic level"). Missing, a dynamic
        // row stands at its rolled level and sends no offset.
        "dynamic-level-curves.json",
        // The guild rules: capacity, ranks, XP per level, the skill tree
        // (features/guilds/data/guild_catalog.h). Missing, guilds are off.
        "guilds.json",
        // The starting areas' T1 processing and crafting stations
        // (world/crafting_catalog.h). Missing, only the crate trade's stand.
        "crafting-stations.json",
        // The station definitions of every tier (features/crafting/data
        // StationQueueSizes): the plot stations' processing queue cap.
        // Missing, a plot station queues without a cap.
        "crafting-station-defs.json",
        // Their recipes (world/crafting_recipes.h), schema crafting-recipes/1;
        // renamed from crafting-recipes.json, which is now develop's raw
        // recipe export (above). Missing, the stations stand and refuse
        // every craft.
        "crafting-station-recipes.json",
        // Their commission boards and turn-in boxes
        // (world/commission_catalog.h). Missing, no board stands.
        "commissions.json",
        // What each commission board a node stands offers, by the board's t61
        // record: Artisan's by the node's ZOI biome, Hunting's and Adventure's
        // by node and node level (by_node), each with its own per_board and
        // refresh_minutes (features/commissions/data/node_board_offers.h).
        // Missing, a node's board opens empty.
        "node-board-offers.json",
        // What an item's use does -- a food's, a potion's or a scroll's cast,
        // a loot box's table (items/item_activation_catalog.h) -- and the
        // reward tables a box rolls (items/loot_tables.h). Missing, a used
        // consumable is logged and ignored and the client answers that the
        // ability is not loaded.
        "item-activations.json", "reward-tables.json",
        // What each creature's death rolls (items/creature_loot.h). Missing,
        // a creature dies and drops nothing.
        "creature-loot.json",
        // The client's ZOI and POI area maps: the zone a creature's spawn
        // point is painted in, whose tables it rolls too. Missing, no
        // creature rolls a zone's tables.
        "creature-zones.json",
        // The starting areas' characters: names, looks, voices and dialogues
        // (world/starter_npc_catalog.h). Missing, they stand nameless and mute.
        "starter-npcs.json",
        // Supplemental node-layout characters, merged into the same catalog once at first use.
        "node-layout-npcs.json",
        // The weapons and tools lying at both starts (world/world_pickups.h).
        // Missing, nothing lies there.
        "world-pickups.json",
        // The objects the starting areas' quests are done at
        // (world/quest_objects.h). Missing, none stands and every quest
        // that needs one stops at it.
        "quest-objects.json",
        // Static plain-Actor world props on Verra_World_Master (camp tents, crates, watchtowers;
        // features/world_props, design generator, #1497/#81).
        "world-props.json",
        // The starting areas' story quests (world/story_quest_catalog.h).
        // Missing, no quest is granted or offered.
        "story-quests.json",
        // The ships, the Rowboat and the harbours that take them
        // (world/boats/boat_catalog.h). Missing, no harbour window opens and
        // no boat sails.
        "boats.json",
        // The two starting areas' player starts (world/starting_zones.h).
        // Missing, every character begins at the configured spawn.
        "starting-zones.json",
        // Sport fishing (docs/sport-fishing.md). Missing, every sport cast and chum is refused.
        "sport-fishing.json",
        // AFK fishing: the interactions by region, the ZOI regions, the rods' tiers and the cast's sections
        // (world/fishing/fishing_catalog.h; missing, Cast Fishing Pole is refused), and the water a cast needs near
        "fishing.json", "water-volumes.json",   // (world/water_volumes.h; missing, the navmesh is asked instead)
        // The world's lava and kill floors (features/players/data/env_hit_volumes.h). Missing, no lava burns.
        "env-hit-volumes.json",
        // Which recipe an item teaches (features/crafting/data/recipe_items.h).
        // Missing, a recipe item is consumed and teaches nothing.
        "recipe-items.json",
        // What a Deconstruction Kit takes apart and gives back (features/deconstruction/data/deconstruction_catalog.h).
        // Missing, no item is a kit and every request is refused.
        "item-deconstruction.json",
        // Gear enchanting: the level table, the item, scroll and charm defs, the grade multipliers, the percent stats
        // and the enchantable items (features/enchanting/data/enchanting_catalog.h). Missing, no item can be
        // enchanted: a scroll opens no window and a stored level adds no stats; the server logs `NO ENCHANTING DATA`
        // when it loads the item catalogs.
        "enchanting.json",
        // The 244 freehold estates of Verra_World_Master: ids, names, ReplicationIDs and boxes
        // (features/freeholds/data/freehold_estate_catalog.h). Missing, no estate is known.
        "freehold-estates.json",
        // The 37 Rooting Balls and what each plants (features/freeholds/data/freehold_plant_catalog.h). Missing, no Rooting Ball is known.
        "freehold-plantables.json",
        // The six Destiny tracks (features/destinies/data/destiny_catalog.h). Missing, the Destinies window is answered with no tracks.
        "destinies.json",
        // The roads and what each gives a mount at its node's level (world/road_network.h, docs/mounts.md "Roads").
        // Missing either, no road is known and no mount gets the road buff.
        "roads.json", "road-presets.json",
        // The ZOI rows with an entry rule: what a lawless zone gives and applies (features/lawless/data/lawless_zones.h, docs/lawless-zones.md).
        // Missing, no lawless zone is known.
        "zoi-entry-rules.json",
        "wars.json",
        // The world's random events and the Harbinger: calendar slots, quests, objectives, toasts and reward tables
        // (features/dynamic_events/data/world_event_catalog.h, design generator).
        "world-events.json",
        // PvP force-flag / Corruption tier effect ids and kill/death Corruption formula parameters
        // (features/pvp/data/pvp_rules.h).
        "pvp-rules.json",
        "pet-rules.json",
        "harbinger-rules.json",
        // The ids the client mod adds to four of the client's lists (features/client_mod/data/list_additions.h). Missing,
        // the mod is answered `lists:0 0` and adds nothing.
        "client-list-additions.json"};
    std::vector<std::string> missing;
    for (const auto* record : kRecords)
        if (!fs::exists(directory / record)) missing.push_back(record);
    if (missing.empty()) {
        spdlog::info("Design data directory: {} (complete)", directory.string());
        return;
    }
    spdlog::warn("Design data directory: {} is missing {} of {} records:",
                 directory.string(), missing.size(), std::size(kRecords));
    for (const auto& record : missing) spdlog::warn("  missing: {}", record);
    spdlog::warn("Without item-definitions.json only the starter items can be granted or equipped.");
}

// Whether stdout goes to a terminal. When it does not, something is already
// writing every line to a file -- test harnesses redirect it
// to `logs/aoc_server.out`, which is what the live map and
// `tools/verify_population_cycle.py` read -- and a file sink beside it writes
// the whole log a second time. At debug level that was 1.5 GB twice in
// 45 minutes on 2026-09-19.
static bool stdout_is_a_terminal() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
}

// ─── Main ───────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    // Setup logging — console + timestamped file in logs/
    auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

    // Generate timestamp-based log filename
    auto now_t = std::chrono::system_clock::now();
    auto now_tt = std::chrono::system_clock::to_time_t(now_t);
    std::tm now_tm{};
#ifdef _WIN32
    localtime_s(&now_tm, &now_tt);
#else
    localtime_r(&now_tt, &now_tm);
#endif
    char ts_buf[64];
    std::strftime(ts_buf, sizeof(ts_buf), "%Y%m%d-%H%M%S", &now_tm);
    std::string log_ts(ts_buf);

    // A file of its own only when nobody else is keeping one. Started from a
    // terminal that is still the convenient thing; started by the launcher it
    // would only duplicate what the redirect already holds.
    // Counts the warnings and errors for arise_log_messages_total (features/metrics); always installed, it costs one atomic add.
    auto log_feed = std::make_shared<aoc::gm_tools::LogFeed>();
    // The quiet tags (AOC_LOG_QUIET_TAGS, config/quiet_log_tags.h) keep the per-hit and per-tick info lines off stdout and the
    // file; the counter and the GM tool's feed still see every line.
    const auto quiet_tags = aoc::config::parse_quiet_tags(aoc::config::dev_settings::text("AOC_LOG_QUIET_TAGS"));
    const auto quieted = [&](spdlog::sink_ptr sink) -> spdlog::sink_ptr {
        if (quiet_tags.empty()) return sink;
        return std::make_shared<aoc::config::QuietTagsSink>(std::move(sink), quiet_tags);
    };
    std::vector<spdlog::sink_ptr> sinks{quieted(console_sink), std::make_shared<aoc::metrics::LogCountSink>(), log_feed};
    std::string log_filename;
    if (stdout_is_a_terminal()) {
        fs::create_directories("logs");
        log_filename = "logs/emu-" + log_ts + ".log";
        sinks.push_back(quieted(std::make_shared<spdlog::sinks::basic_file_sink_mt>(log_filename, true)));
    }

    // Queued: a stalled stdout (the journal) drops the oldest lines instead of holding the game (config/server_log.h).
    auto logger = aoc::config::make_server_logger("multi", sinks);
    spdlog::set_default_logger(logger);
    spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] %v");
    // A warning or worse is flushed at once; everything below is flushed
    // once a second by spdlog's own periodic flusher. Flushing on every info
    // line -- which is what this did -- cost a synchronous write per line on
    // the thread that was handling the packet or draining the hits, and in
    // play that was 145 lines a second (docs/open-defects.md, "Latency").
    spdlog::flush_on(spdlog::level::warn);
    spdlog::flush_every(std::chrono::seconds(1));
    if (log_filename.empty())
        spdlog::info("Log: stdout only, which is redirected -- no second copy is written");
    else
        spdlog::info("Log file: {}", log_filename);

    // ── CLI parsing ─────────────────────────────────────────────────────────
    CLI::App app{"AOC Server Emulator - Ashes of Creation backend emulation"};

    int         grpc_port      = 443;
    std::string game_ip        = "127.0.0.1";
    int         game_port      = 7777;
    std::string tls_cert_path  = "";
    std::string tls_key_path   = "";
    bool        no_tls         = false;
    std::string branch_id      = "main";
    std::string log_level      = "info";
    std::string game_exe       = "AOC\\Binaries\\Win64\\AOCClient-Win64-Shipping.exe";
    std::string game_path      = "";

    app.add_option("--port", grpc_port, "gRPC listen port")->default_val(443);
    app.add_option("--game-ip", game_ip, "Game server IP returned to client")->default_val("127.0.0.1");
    app.add_option("--game-port", game_port, "Game server port")->default_val(7777);
    app.add_option("--tls-cert", tls_cert_path, "TLS certificate PEM file");
    app.add_option("--tls-key", tls_key_path, "TLS private key PEM file");
    app.add_flag("--no-tls", no_tls, "Disable TLS (insecure)");
    app.add_option("--branch-id", branch_id, "Game branch ID")->default_val("main");
    app.add_option("--log-level", log_level, "Log level")->default_val("info");
    app.add_option("--game-exe", game_exe, "Game executable relative path")->default_val("AOC\\Binaries\\Win64\\AOCClient-Win64-Shipping.exe");
    app.add_option("--game-path", game_path, "Game installation path");

    std::string proxy_target = "";
    std::string proxy_sni    = "localhost";
    app.add_option("--proxy", proxy_target,
        "Proxy mode: forward XClient traffic to upstream server IP");
    app.add_option("--proxy-sni", proxy_sni,
        "TLS hostname override for proxy connection")->default_val("localhost");

    std::string proxy_log_path = "";
    auto* proxy_log_opt = app.add_option("--proxy-log", proxy_log_path,
        "Write the structured JSONL wire trace (logs/trace-<ts>.jsonl, or the given path). "
        "Off without this flag: the capture costs a JSON build and a hex dump per packet.")
        ->expected(0, 1);

    std::string udp_proxy_target = "";
    app.add_option("--udp-proxy", udp_proxy_target,
        "UDP relay mode: forward game UDP traffic to real server (e.g. ec2-host.compute.amazonaws.com:7229)");

    bool local_game = false;
    app.add_flag("--local-game", local_game,
        "Hybrid mode: proxy gRPC to real server but handle UDP game traffic locally (no relay)");

    bool use_ds = false;
    app.add_flag("--ds", use_ds,
        "External DS mode: skip UDP GameServer (real UE5 DS handles port 7777)");

    std::string replay_file = "";
    app.add_option("--replay", replay_file,
        "Replay mode: replay recorded server packets from binary trace file");

    uint32_t replay_max_packets = 0;
    app.add_option("--replay-max-packets", replay_max_packets,
        "Truncate replay after N packets (0 = unlimited). Use for bootstrap-only tests.");

    // Road A — Phase B.0 (2026-04-26): pure-native bootstrap.
    // With --native, replay is normally LOADED (so the WorldBootstrapEmitter
    // can splice captured bytes via send_captured_packet) AND the legacy
    // replay_loop thread also runs in parallel.  This flag turns OFF the
    // legacy thread so the NativeConnectSequencer is the SOLE driver of
    // the post-NMT bootstrap stream.
    bool no_position_persistence = false;
    app.add_flag("--no-position-persistence", no_position_persistence,
                 "Do not checkpoint character positions to the database or restore them at spawn");
    bool no_replay_loop = false;
    app.add_flag("--no-replay-loop", no_replay_loop,
        "(--native only) Load --replay file for splice access but do NOT "
        "start the legacy replay_loop thread.  Pure-native = "
        "--native --replay <file> --no-replay-loop.");

    std::string custom_name = "";
    app.add_option("--custom-name", custom_name,
        "Character name for native mode (--native).  In replay mode this "
        "is ignored (replay sends the captured name).  Default = empty "
        "(native mode falls back to 'PlayerOne').");

    // ── Tier-1 property overrides (replay-mode byte patches) ─────────
    // All default to -1 (skip).  See docs/TIER-1-PROPERTY-PATCHER.md.
    int32_t custom_level       = -1;
    int32_t custom_hp_current  = -1;
    int32_t custom_hp_max      = -1;
    int32_t custom_mp_current  = -1;
    int32_t custom_mp_max      = -1;
    int32_t custom_stamina_max = -1;
    int32_t custom_gold        = -1;
    int32_t custom_xp_current  = -1;
    int32_t custom_str         = -1;
    int32_t custom_dex         = -1;
    int32_t custom_int         = -1;
    int32_t custom_vit         = -1;
    int32_t custom_class_id    = -1;
    int32_t custom_race_id     = -1;
    app.add_option("--custom-level",       custom_level,       "Character level override (-1=skip, 1-60)");
    app.add_option("--custom-hp",          custom_hp_current,  "Current HP override");
    app.add_option("--custom-hp-max",      custom_hp_max,      "Max HP override");
    app.add_option("--custom-mp",          custom_mp_current,  "Current MP override");
    app.add_option("--custom-mp-max",      custom_mp_max,      "Max MP override");
    app.add_option("--custom-stamina",     custom_stamina_max, "Max Stamina override");
    app.add_option("--custom-gold",        custom_gold,        "Gold override");
    app.add_option("--custom-xp",          custom_xp_current,  "Current XP override");
    app.add_option("--custom-str",         custom_str,         "STR stat override");
    app.add_option("--custom-dex",         custom_dex,         "DEX stat override");
    app.add_option("--custom-int",         custom_int,         "INT stat override");
    app.add_option("--custom-vit",         custom_vit,         "VIT stat override");
    app.add_option("--custom-class-id",    custom_class_id,    "Class ID override (17748=Cleric captured)");
    app.add_option("--custom-race-id",     custom_race_id,     "Race ID override (captured_race_id must be set first)");

    // Captured-value overrides (only needed if your replay file has
    // different starting state than the defaults).
    int32_t cap_level    = -1;
    int32_t cap_hp_max   = -1;
    int32_t cap_gold     = -1;
    int32_t cap_class_id = -1;
    int32_t cap_race_id  = -1;
    app.add_option("--captured-level",    cap_level,    "Override default captured level value (1)");
    app.add_option("--captured-hp-max",   cap_hp_max,   "Override default captured hp_max (100)");
    app.add_option("--captured-gold",     cap_gold,     "Override default captured gold (0)");
    app.add_option("--captured-class-id", cap_class_id, "Override default captured class (17748=Cleric)");
    app.add_option("--captured-race-id",  cap_race_id,  "Override default captured race (-1=disabled)");

    // ── Path X / V3 — synthetic property emit (2026-04-26) ────────────
    bool     v3_emit                  = false;
    uint32_t v3_target_channel        = 3;
    uint32_t v3_num_properties        = 256;
    bool     v3_reliable              = false;
    bool     v3_has_mbg               = true;     // empirical: capture sets this
    bool     v3_rep_paused             = false;   // matches captured root-actor bunches (rp=0)
    std::string v3_test_mode          = "";        // "" / "spectator" / "score"
    uint32_t v3_cmd_name              = 0x6A;   // observed in pkt#104
    uint32_t v3_cmd_level             = 28;
    uint32_t v3_cmd_health            = 0;
    uint32_t v3_cmd_max_health        = 0;
    uint32_t v3_cmd_gold              = 0;
    std::string v3_name_override = "";
    app.add_flag  ("--v3-emit",            v3_emit,            "Path X: enable synthetic property-update bunch after replay");
    app.add_option("--v3-name",            v3_name_override,   "V3: separate name for V3 emit (overrides --custom-name for V3 only)");
    app.add_option("--v3-channel",         v3_target_channel,  "V3: target channel (default 3 = PC)");
    app.add_option("--v3-num-properties",  v3_num_properties,  "V3: NumProperties for cmd_handle SerializeInt width (default 256)");
    app.add_flag  ("--v3-reliable",        v3_reliable,        "V3: send bunch reliable (false = fire-and-forget)");
    app.add_option("--v3-has-mbg",         v3_has_mbg,         "V3: bHasMustBeMappedGUIDs header bit (default 1; capture sets this on all ch=3 updates)");
    app.add_flag  ("--v3-rep-paused",      v3_rep_paused,      "V3: bIsReplicationPaused override (default false=0, matching captured root-actor bunches; set to send rp=1)");
    app.add_option("--v3-test-mode",       v3_test_mode,       "V3: test mode override. ''=normal Name update, 'spectator'=set bIsSpectator=true (visible: HUD vanishes), 'score'=set Score=99999 (may not be visible)");
    app.add_option("--v3-cmd-name",        v3_cmd_name,        "V3: cmd_handle for CharacterName (default 0x6A)");
    app.add_option("--v3-cmd-level",       v3_cmd_level,       "V3: cmd_handle for Level (default 28)");
    app.add_option("--v3-cmd-health",      v3_cmd_health,      "V3: cmd_handle for Health (default 0 = skip)");
    app.add_option("--v3-cmd-max-health",  v3_cmd_max_health,  "V3: cmd_handle for MaxHealth (default 0 = skip)");
    app.add_option("--v3-cmd-gold",        v3_cmd_gold,        "V3: cmd_handle for Gold (default 0 = skip)");

    bool native_mode = false;
    app.add_flag("--native", native_mode,
        "Path B: run in AUTHORITATIVE-SERVER mode.  Instead of replaying "
        "captured packets, the server emits all world/PC/property data from "
        "live state via NativeConnectSequencer.  M1.0 (scaffolding) currently "
        "completes NMT handshake then logs stubs; M1.1-M1.4 will progressively "
        "fill in bootstrap, PC open, properties, and input handling.");

    bool use_embedded_bootstrap = false;
    app.add_flag("--use-embedded-bootstrap", use_embedded_bootstrap,
        "Phase 1 (no-replay path): load the 400-packet bootstrap from compiled-in "
        "data (protocol/bootstrap/bootstrap_data.h) instead of a trace file. "
        "The server runs with no external data file.");

    std::string generator_config = "";
    app.add_option("--generators", generator_config,
        "Phase D1: path to generated_channels.json (pull-tick bunch generators)");

    bool verbose_bunches = false;
    app.add_flag("--verbose-bunches", verbose_bunches,
        "PHASE 2c: log every outgoing bunch in human-readable form (capped at 200)");
    uint32_t verbose_bunch_limit = 200;
    app.add_option("--verbose-bunch-limit", verbose_bunch_limit,
        "PHASE 2c: cap for --verbose-bunches (0 = unlimited). Default 200.");
    std::string verbose_bunch_log = "";
    app.add_option("--verbose-bunch-log", verbose_bunch_log,
        "PHASE 2c: write [SEND] bunch lines to this file instead of the main emu log");
    uint32_t verbose_bunch_start = 0;
    app.add_option("--verbose-bunch-start", verbose_bunch_start,
        "PHASE 2c: skip the first N replay packets before logging starts (default 0)");

    // ── Session F: live-world pipeline (opt-in) ───────────────────────────
    // When enabled, GameServer stands up a LiveWorld alongside the legacy
    // handshake/replay path.  Every connected client gets registered in the
    // SessionRegistry; the replication-tick thread runs at the configured
    // frequency; an ActorBuilder-backed UDP emitter is ready to fan bunches
    // out.  For Session F the pipeline is an OBSERVER — it watches real
    // clients but doesn't yet drive their packets.  Session G will wire the
    // wire-format parser into the dispatcher and flip this to active.
    bool enable_live_world = false;
    app.add_flag("--enable-live-world", enable_live_world,
        "Session F+G: run the new Session/World/Emit pipeline alongside the "
        "legacy replay path.  With --session-g-send off (default), LiveWorld "
        "observes + produces bytes in dry-run mode.  With --session-g-send on, "
        "real bytes are sent to the client alongside replay traffic.");
    uint32_t live_world_hz = 20;
    app.add_option("--live-world-hz", live_world_hz,
        "Session F: replication-tick frequency when --enable-live-world is on. "
        "Independent of simulation_hz; 0 disables autonomous ticks; default 20 Hz.")
        ->check(CLI::Range(0, 1000));
    bool session_g_send = false;
    app.add_flag("--session-g-send", session_g_send,
        "Session G: actually send LiveWorld-produced bytes via sendto().  "
        "Default OFF (dry-run): bytes are logged but dropped, client unaffected.  "
        "Turn ON only when you want to test Session G output on-wire.");
    bool session_g_no_spawn = false;
    app.add_flag("--session-g-no-spawn", session_g_no_spawn,
        "Session G: skip spawning player actors in LiveWorld (keeps it purely "
        "observer mode even with --enable-live-world).  Useful for diffing "
        "Session F observer mode vs Session G active mode.");
    // Removed: --mutate-disable-pkt104 / --mutate-disable-pkt79 flags
    // (2026-04-23).  ReplayMutator is not wired into the live path
    // anymore — partial-bunch chains made byte-level mutation a dead end.
    // The library stays for Phase III reference; no CLI surface needed.

    // Removed: --allow-variable-name CLI flag (2026-04-23).  Post-hoc
    // FString patching of captured bunches was abandoned entirely in favour
    // of full RepLayout synthesis.  Names (and any other property) now come
    // from live server state written directly by the emitter.  See
    // src/protocol/emit/ for the synthesis path.
    //
    // Removed: --live-pc-spawn / --live-pawn-spawn CLI flags.  They were
    // trying to re-emit fragments of multi-packet logical bunches, which
    // is conceptually impossible.  Phase II will replace them with a
    // full-bunch synthesis path (spawn_player_controller_for_client).

    std::string data_directory = "data";
    app.add_option("--data-dir", data_directory, "Persistent character, progress and inventory directory");
    std::string design_directory = "design";
    app.add_option("--design-dir", design_directory, "Item, stat and ability design records directory");
    std::vector<std::string> config_overlay_args;
    app.add_option("--config-overlay", config_overlay_args,
                   "Overlay directory checked before config/ (repeatable; last wins; overrides $AOC_CONFIG_OVERLAYS)");
    std::string database_url;
    app.add_option("--database-url", database_url,
                   "Postgres connection string for character data (default: $AOC_DATABASE_URL)");
    std::string npc_config;
    app.add_option("--npc-config", npc_config, "NPC placement roster JSON (absolute path recommended)")->check(CLI::ExistingFile);
    std::string monster_blueprints;
    std::string monster_population;
    bool no_monster_population = false;
    auto* monster_population_option = app.add_option("--monster-population", monster_population,
                   "Override the default world population JSON (requires --native)")
        ->check(CLI::ExistingFile);
    app.add_flag("--no-monster-population", no_monster_population,
                 "Disable the default monster population")->excludes(monster_population_option);
    bool no_embersprings = false;
    app.add_flag("--no-embersprings", no_embersprings,
                 "Do not place the Embersprings (config/world/embersprings.json)");
    app.add_option("--monster-blueprints", monster_blueprints,
                   "Directory of monster Blueprint JSON exports; default config/monsters/blueprints")
        ->check(CLI::ExistingDirectory);
    std::string combat_config;
    app.add_option("--combat-config", combat_config,
                   "Combat tuning JSON: reach scales, target body radius, whether a melee swing "
                   "is bounded by the box in front of the character. Absent means the game's own "
                   "numbers (config/combat.json is the shipped example)")->check(CLI::ExistingFile);
    bool restore_equipment = false;
    app.add_flag("--restore-equipment", restore_equipment,
                 "Deliver persisted equipment, appearance and held items after world entry");
    double player_revive_seconds = aoc::net::kDefaultPlayerReviveSeconds;
    app.add_option("--player-revive-seconds", player_revive_seconds,
                   "Seconds a dead player lies before the server respawns them itself, at the respawn "
                   "point the client's own Respawn would get (in place only with none). Default: "
                   "retail's AutoRespawnTime, 360 s, plus a 5 s grace. Always on: it is the one way "
                   "back that needs nothing from the client")
        ->check(CLI::Range(1.0, 86400.0));
    CLI11_PARSE(app, argc, argv);
    {
        std::vector<std::filesystem::path> overlays;
        if (const char* env_overlays = std::getenv("AOC_CONFIG_OVERLAYS"); env_overlays && *env_overlays)
            overlays = aoc::util::parse_config_overlay_env(env_overlays);
        for (const auto& arg : config_overlay_args)
            if (!arg.empty()) overlays.emplace_back(arg);
        aoc::util::set_config_overlays(std::move(overlays));
        const auto active_overlays = aoc::util::config_overlays();
        if (!active_overlays.empty()) {
            std::string joined;
            for (size_t i = 0; i < active_overlays.size(); ++i) {
                if (i > 0) joined += ", ";
                joined += active_overlays[i].string();
            }
            spdlog::info("Config overlays (last wins): {}", joined);
        }
    }
    const bool npc_roster_explicit = !npc_config.empty();
    const auto data_path = std::filesystem::absolute(data_directory).lexically_normal();
    std::filesystem::create_directories(data_path);
    spdlog::info("Persistent character data directory: {}", data_path.string());
    // Unlike the data directory this one is never created: it is deployed, not
    // written, and an empty directory would only hide the missing records.
    const auto design_path =
        std::filesystem::absolute(aoc::util::resolve_runtime_directory(design_directory)).lexically_normal();
    report_design_directory(design_path);
    // Pre-load data-driven rule tables from the resolved --design-dir once at startup
    // so hot combat/caravan paths never stall on lazy JSON parses or miss --design-dir.
    {
        std::error_code ec;
        if (std::filesystem::is_regular_file(design_path / "pvp-rules.json", ec))
            aoc::pvp::load_pvp_rules(design_path / "pvp-rules.json");
        if (std::filesystem::is_regular_file(design_path / "city-nodes.json", ec))
            aoc::net::load_node_turn_in(design_path / "city-nodes.json");
        if (std::filesystem::is_regular_file(design_path / "pet-rules.json", ec))
            aoc::world::pet_automation_detail::load_pet_rules(design_path / "pet-rules.json");
        if (std::filesystem::is_regular_file(design_path / "ability-targeting.json", ec)) {
            aoc::abilities::load_volley_footprints(design_path / "ability-targeting.json");
            aoc::abilities::load_sweep_rules(design_path / "ability-targeting.json");
            aoc::combat::load_body_montage_rules(design_path / "ability-targeting.json");
        }
        if (std::filesystem::is_regular_file(design_path / "effect-records.json", ec))
            aoc::world::threat::load_threat_overrides(design_path / "effect-records.json");
        if (std::filesystem::is_regular_file(design_path / "harbinger-rules.json", ec)) {
            aoc::dynamic_events::harbinger::load_rules(design_path / "harbinger-rules.json");
            aoc::dynamic_events::harbinger::load_actor_functions(design_path / "harbinger-rules.json");
        }
    }

    if (native_mode) {
        try {
            const auto loaded = aoc::net::load_npc_roster(npc_config);
            for (const auto& placement : loaded.roster.placements()) {
                if (placement.role == aoc::world::NpcRole::Vendor ||
                    !aoc::protocol::actors::find_npc_template(placement.archetype))
                    throw std::runtime_error("NPC '" + placement.id +
                        "' has no supported spawn template for its archetype/role");
            }
            npc_config = loaded.path.string();
            spdlog::info("NPC roster: {} entries from {}", loaded.roster.placements().size(), npc_config);
        } catch (const std::exception& error) {
            spdlog::error("{}", error.what());
            return 1;
        }
    }

    // Character data lives in the operator's Postgres (docs/persistence.md).
    // The credentials belong in the environment rather than in a command line
    // every process table shows, so the flag only overrides $AOC_DATABASE_URL.
    if (database_url.empty()) {
        if (const char* from_environment = std::getenv("AOC_DATABASE_URL")) database_url = from_environment;
    }
    if (database_url.empty()) {
        spdlog::error("No database configured. Set AOC_DATABASE_URL (or pass --database-url), "
                      "e.g. postgresql://aoc:secret@127.0.0.1:5432/arise");
        return 1;
    }
    std::unique_ptr<aoc::storage::pg::Database> database;
    // The live rates (features/live_rates): made here, read once before the game server starts (below) and polled from then on.
    // Declared after the database, so it stops before it.
    std::unique_ptr<aoc::live_rates::LiveRatesPoller> live_rates;
    try {
        // Connecting here rather than at the first login: a server that cannot
        // reach its database must say so at startup, not when a player logs in.
        // Two roles, when the operator split them (docs/persistence.md "Roles"): the migrations run as the owner of
        // the schema over $AOC_MIGRATION_DATABASE_URL, one connection that is closed again before the server runs,
        // and the runtime pool connects as a role that cannot write money and items except through the checked
        // functions. Without it one URL does both, as before.
        database = std::make_unique<aoc::storage::pg::Database>(database_url);
        if (const char* migration_url = std::getenv("AOC_MIGRATION_DATABASE_URL"); migration_url && *migration_url) {
            aoc::storage::pg::Database migrator(migration_url, 1);
            // Both URLs must name the same database: an owner URL left in a .env while AOC_DATABASE_URL points at a
            // copy would migrate the one and serve the other. Checked before anything is migrated.
            const auto where = [](aoc::storage::pg::Database& db) {
                return db.session()
                    .exec("select current_database() || ' at ' || coalesce(host(inet_server_addr()), 'a local socket')"
                          " || ' port ' || coalesce(inet_server_port()::text, '?')")
                    .text(0, 0);
            };
            const auto owner_at = where(migrator), server_at = where(*database);
            if (owner_at != server_at) {
                spdlog::error("AOC_MIGRATION_DATABASE_URL names {} but AOC_DATABASE_URL names {}; refusing to migrate "
                              "one database and serve another. Unset AOC_MIGRATION_DATABASE_URL or point both at the "
                              "same database.", owner_at, server_at);
                return 1;
            }
            spdlog::info("Character database migrated as its owner (schema version {})",
                         aoc::storage::pg::apply_schema(migrator));
        }
        // With a separate owner this finds nothing to apply: it only reads the versions as the runtime role, which
        // refuses a database holding a migration this build does not know and proves the role can read them.
        const auto schema_version = aoc::storage::pg::apply_schema(*database);
        aoc::storage::pg::require_server_functions(*database);
        spdlog::info("Character database ready (schema version {})", schema_version);
    } catch (const aoc::storage::pg::DatabaseError& error) {
        spdlog::error("Cannot use the character database: {}", error.what());
        // 42501: the role lacks a privilege. After tools/db/roles.sql that is the restricted server role meeting a
        // migration it may not run, or a development login that no longer owns what roles.sql moved.
        if (error.sqlstate() == "42501")
            spdlog::error("The database role in AOC_DATABASE_URL is missing a privilege. If tools/db/roles.sql was run: "
                          "set AOC_MIGRATION_DATABASE_URL to the arise_owner login so migrations run as the owner, or "
                          "use a login that is a member of arise_owner (docs/persistence.md \"Roles\").");
        return 1;
    } catch (const std::exception& error) {
        spdlog::error("Cannot use the character database: {}", error.what());
        return 1;
    }

    // Auto-detect game path if not provided.
    // 1) GAME_ROOT env override (set by launch scripts / the user).
    if (game_path.empty()) {
        if (const char* gr = std::getenv("GAME_ROOT")) {
            std::error_code ec;
            if (gr[0] != '\0' && fs::exists(gr, ec)) {
                game_path = gr;
                spdlog::info("Using GAME_ROOT game path: {}", game_path);
            }
        }
    }
    // 2) Common Steam library locations.  NOTE: use the non-throwing
    //    fs::exists(path, error_code) overload — the throwing overload aborts
    //    the process (STATUS_STACK_BUFFER_OVERRUN) when a hardcoded path lives
    //    on a drive letter that does not exist on this machine.
    if (game_path.empty()) {
        const std::vector<std::string> steam_paths = {
            "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Ashes of Creation\\Game",
            "C:\\Program Files\\Steam\\steamapps\\common\\Ashes of Creation\\Game",
            "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Ashes of Creation Playtest\\Game",
        };
        for (const auto& p : steam_paths) {
            std::error_code ec;
            if (fs::exists(p, ec)) {
                game_path = p;
                spdlog::info("Auto-detected game path: {}", game_path);
                break;
            }
        }
    }

    // Set log level
    if (log_level == "trace")      spdlog::set_level(spdlog::level::trace);
    else if (log_level == "debug") spdlog::set_level(spdlog::level::debug);
    else if (log_level == "info")  spdlog::set_level(spdlog::level::info);
    else if (log_level == "warn")  spdlog::set_level(spdlog::level::warn);
    else if (log_level == "error") spdlog::set_level(spdlog::level::err);

    spdlog::info("================================================================");
    spdlog::info("  AOC Server Emulator v0.1.0");
    spdlog::info("  Ashes of Creation - Backend Emulation Server");
    spdlog::info("================================================================");

    // ── Setup TLS ───────────────────────────────────────────────────────────
    std::shared_ptr<grpc::ServerCredentials> credentials;

    if (no_tls) {
        spdlog::warn("TLS disabled! Using insecure channel.");
        credentials = grpc::InsecureServerCredentials();
    } else {
        // Auto-generate certs if not provided
        if (tls_cert_path.empty() || tls_key_path.empty()) {
            fs::path certs_dir = fs::current_path() / "certs";
            fs::create_directories(certs_dir);

            // Prefer combined server.pem; fall back to server.crt
            fs::path pem_path = certs_dir / "server.pem";
            fs::path crt_path = certs_dir / "server.crt";
            tls_key_path = (certs_dir / "server.key").string();

            if (fs::exists(pem_path)) {
                tls_cert_path = pem_path.string();
                spdlog::info("Loaded TLS certificates (server.pem)");
            } else if (fs::exists(crt_path)) {
                tls_cert_path = crt_path.string();
                spdlog::info("Loaded TLS certificates (server.crt)");
            } else {
                tls_cert_path = crt_path.string();
                if (!generate_self_signed_cert(tls_cert_path, tls_key_path)) {
                    spdlog::error("Cannot generate TLS certificates. Use --no-tls to run without TLS.");
                    return 1;
                }
            }

            if (!fs::exists(tls_key_path)) {
                spdlog::error("TLS key not found at {} — cannot continue.", tls_key_path);
                return 1;
            }
        }

        try {
            std::string cert_pem = read_file_contents(tls_cert_path);
            std::string key_pem  = read_file_contents(tls_key_path);

            grpc::SslServerCredentialsOptions ssl_opts;
            ssl_opts.pem_key_cert_pairs.push_back({key_pem, cert_pem});
            // Don't require client certificates
            ssl_opts.client_certificate_request =
                GRPC_SSL_DONT_REQUEST_CLIENT_CERTIFICATE;

            credentials = grpc::SslServerCredentials(ssl_opts);
            spdlog::info("TLS enabled");
        } catch (const std::exception& e) {
            spdlog::error("Failed to load TLS certificates: {}", e.what());
            return 1;
        }
    }

    // ── Create services ─────────────────────────────────────────────────────
    AuthServiceImpl auth_service;

    LauncherServiceImpl::Config launcher_config;
    launcher_config.game_server_ip   = game_ip;
    launcher_config.game_server_port = game_port;
    launcher_config.branch_id        = branch_id;
    launcher_config.executable       = game_exe;
    launcher_config.file_storage     = game_path;
    LauncherServiceImpl launcher_service(launcher_config);

    // The lobby reads its character list in its constructor, and a list it
    // cannot read must stop the server rather than start it with an empty one:
    // the next character create would then sync that empty list back and take
    // every existing character with it. Reported here instead of escaping main
    // as an uncaught exception.
    std::optional<XClientServiceImpl> lobby;
    try {
        lobby.emplace(std::vector<WorldConfig>{}, *database);
    } catch (const std::exception& error) {
        spdlog::error("Cannot read the character list: {}", error.what());
        return 1;
    }
    XClientServiceImpl& xclient_service = *lobby;

    // ── Who a lobby stream belongs to (AOC_AUTH; docs/accounts.md "The game token") ─────────────────────────────
    // require needs the one account function the server's role may execute, so a missing grant stops the server here
    // and not at the first player; allow starts on a database without it (a development one): a presented token then
    // fails to resolve and the stream is the development account, with a warning.
    const bool auth_required = aoc::config::dev_settings::choice("AOC_AUTH") == "require";
    if (const auto problem = aoc::accounts::auth_startup_error(auth_required, !proxy_target.empty()); !problem.empty()) {
        spdlog::error("{}", problem);
        return 1;
    }
    if (!auth_required && proxy_target.empty() && !aoc::accounts::is_loopback_host(game_ip))
        spdlog::warn("[Auth] ********** AOC_AUTH=allow on a host that is not loopback (--game-ip {}): EVERY client without a valid game token "
                     "is bound to the development account (shared, outside the character cap and the name index). A live host MUST run "
                     "AOC_AUTH=require. **********", game_ip);
    if (auth_required) {
        try {
            aoc::storage::pg::require_server_account_functions(*database);
        } catch (const aoc::storage::pg::DatabaseError& error) {
            spdlog::error("AOC_AUTH=require: {}", error.what());
            return 1;
        }
    }
    aoc::accounts::RateConfig bind_limits;
    bind_limits.bind_per_ip_per_min = aoc::config::dev_settings::uint("AOC_AUTH_BIND_RATE_PER_MIN");
    bind_limits.bind_burst = aoc::config::dev_settings::uint("AOC_AUTH_BIND_BURST");
    aoc::accounts::GameTokenResolver game_tokens(*database, bind_limits);
    xclient_service.set_account_binding(&game_tokens, auth_required);
    xclient_service.set_shop_url(aoc::config::dev_settings::text("AOC_SHOP_RETURN_URL"));
    auth_service.set_account_binding(&game_tokens, auth_required);
    spdlog::info("[Auth] lobby streams: {}", auth_required ? "a valid game token is required (AOC_AUTH=require)"
                                                           : "without a valid game token the development account is bound (AOC_AUTH=allow)");

    // ── UDP tunnel (secure-connections/PLAN.md 2.5-2.6; net/connection/udp_tunnel.h) ──
    // Declared before the game server so it outlives it, like the entry tickets. Replay and native both accept the
    // tunnel (0xA1), so the table is always there (~1.6 MB); a DS or relay run has no game socket of ours to tunnel
    // to, so it has neither table nor service (the launcher then gets UNIMPLEMENTED from Tunnel/Open). AOC_UDP_TUNNEL=off
    // does the same on purpose: it is the rollout stage before the launcher that carries a game token is out.
    const std::string tunnel_mode = aoc::config::dev_settings::choice("AOC_UDP_TUNNEL");
    const bool tunnel_required = tunnel_mode == "require";
    const bool tunnel_off = tunnel_mode == "off";  // no table, no service: Tunnel/Open answers UNIMPLEMENTED (docs/udp-tunnel.md section 7)
    std::optional<aoc::net::UdpTunnels> udp_tunnels;
    std::unique_ptr<grpc::Service> tunnel_service;
    const bool tunnel_wanted = !use_ds && udp_proxy_target.empty() && !tunnel_off;
    if (tunnel_wanted) {
        udp_tunnels.emplace(aoc::net::UdpTunnels::kDefaultSlots, 0,
                            std::chrono::seconds(aoc::config::dev_settings::uint("AOC_UDP_TUNNEL_IDLE_S")));
        xclient_service.set_tunnels(&*udp_tunnels);  // only for the Play log line; the gRPC server stops before the table goes
        // The advertised UDP endpoint is where the game socket really listens (the launcher's far side).
        // The launcher authenticates with its game token (OpenRequest.access_token); game_tokens outlives the service.
        tunnel_service = aoc::tunnel::create_tunnel_service(
            *udp_tunnels, game_tokens, auth_required, game_ip, static_cast<uint16_t>(game_port), tunnel_required);
    }
    const bool require_tunnel = tunnel_required && tunnel_wanted;
    if (tunnel_required && !tunnel_wanted)
        spdlog::warn("[Tunnel] AOC_UDP_TUNNEL=require has no effect in DS or relay mode: there is no game socket to tunnel to");
    spdlog::info("[Tunnel] mode: {}", tunnel_off ? "off" : !tunnel_wanted ? "off (DS/relay)" : require_tunnel ? "require" : "allow");
    if (tunnel_off && !use_ds && udp_proxy_target.empty())
        spdlog::warn("[Tunnel] mode off: game UDP and entry tickets travel in plaintext, and Tunnel/Open answers "
                     "UNIMPLEMENTED so the launcher plays unencrypted; only for the rollout stage before launcher 0.1.32 is out");
    if (tunnel_wanted && !require_tunnel && game_ip != "127.0.0.1" && game_ip != "localhost" && game_ip != "::1")
        spdlog::warn("[Tunnel] tunnel not required: plaintext clients are accepted and tickets can be sniffed on the path "
                     "(AOC_UDP_TUNNEL=require for production)");
    if (require_tunnel && game_port == static_cast<int>(aoc::tunnel::kLoopbackPort))
        spdlog::warn("[Tunnel] --game-port {} is the launcher's loopback port: on a machine that runs both, the launcher "
                     "cannot bind 127.0.0.1:{} while this server owns 0.0.0.0:{}; use another --game-port",
                     game_port, game_port, game_port);
    // In require mode the retail client dials PlayReply's address only (protocol notes, "Where the client's
    // game address comes from"), and the launcher
    // listens on the loopback port; the server's own game socket keeps binding --game-port.
    if (require_tunnel)
        xclient_service.set_game_address("127.0.0.1", static_cast<int>(aoc::tunnel::kLoopbackPort));
    else
        xclient_service.set_game_address(game_ip, game_port);

    // ── Start UDP Game Server ───────────────────────────────────────────────
    std::unique_ptr<GameServerControl> game_server;
    if (!use_ds) {
        GameServerConfig gs_config;
        gs_config.log_feed = log_feed;
        gs_config.data_directory = data_path;
        gs_config.design_directory = design_path;
        gs_config.database = database.get();
        gs_config.entry_tickets = &xclient_service.entry_tickets();
        gs_config.tunnels = udp_tunnels ? &*udp_tunnels : nullptr;
        gs_config.require_tunnel = require_tunnel;
        gs_config.npc_config = npc_config;
        gs_config.npc_roster_explicit = npc_roster_explicit;
        gs_config.monster_population_enabled = !no_monster_population;
        gs_config.embersprings_enabled = !no_embersprings;
        if (!monster_population.empty())
            gs_config.monster_population = fs::absolute(monster_population).lexically_normal().string();
        if (!monster_blueprints.empty())
            gs_config.monster_blueprints = fs::absolute(monster_blueprints).lexically_normal().string();
        gs_config.combat_config = combat_config;
        if (!combat_config.empty()) {
            gs_config.combat = aoc::abilities::CombatSettings::load(combat_config);
            spdlog::info("Combat tuning from {}: melee x{:.2f}, ranged x{:.2f}, body x{:.2f}, "
                         "facing {}", combat_config, gs_config.combat.melee_reach_scale,
                         gs_config.combat.ranged_reach_scale, gs_config.combat.body_radius_scale,
                         gs_config.combat.melee_requires_facing ? "enforced" : "ignored");
        }
        gs_config.restore_equipment_at_login = restore_equipment;
        gs_config.player_revive_seconds = player_revive_seconds;
        gs_config.bind_ip      = "0.0.0.0";
        gs_config.port         = game_port;
        gs_config.relay_target = udp_proxy_target;  // empty = emulation mode
        gs_config.replay_file  = replay_file;        // empty = normal, else replay mode
        gs_config.replay_max_packets = replay_max_packets;
        gs_config.disable_replay_loop = no_replay_loop;  // Road A — Phase B.0
        gs_config.position_persistence = !no_position_persistence;
        gs_config.custom_name = custom_name;          // Path B: char name for native mode

        // ── Tier-1 property overrides wired from CLI ─────────────────
        gs_config.custom_level        = custom_level;
        gs_config.custom_hp_current   = custom_hp_current;
        gs_config.custom_hp_max       = custom_hp_max;
        gs_config.custom_mp_current   = custom_mp_current;
        gs_config.custom_mp_max       = custom_mp_max;
        gs_config.custom_stamina_max  = custom_stamina_max;
        gs_config.custom_gold         = custom_gold;
        gs_config.custom_xp_current   = custom_xp_current;
        gs_config.custom_str          = custom_str;
        gs_config.custom_dex          = custom_dex;
        gs_config.custom_int_stat     = custom_int;
        gs_config.custom_vit          = custom_vit;
        gs_config.custom_class_id     = custom_class_id;
        gs_config.custom_race_id      = custom_race_id;
        if (cap_level    >= 0) gs_config.captured_level    = cap_level;
        if (cap_hp_max   >= 0) gs_config.captured_hp_max   = cap_hp_max;
        if (cap_gold     >= 0) gs_config.captured_gold     = cap_gold;
        if (cap_class_id >= 0) gs_config.captured_class_id = cap_class_id;
        if (cap_race_id  >= 0) gs_config.captured_race_id  = cap_race_id;

        // ── Path X / V3 wiring ──
        gs_config.v3_emit_enabled         = v3_emit;
        gs_config.v3_custom_name          = v3_name_override;
        gs_config.v3_target_channel       = v3_target_channel;
        gs_config.v3_num_properties       = v3_num_properties;
        gs_config.v3_reliable             = v3_reliable;
        gs_config.v3_has_mbg              = v3_has_mbg;
        gs_config.v3_rep_paused_override  = v3_rep_paused;
        gs_config.v3_test_mode            = v3_test_mode;
        gs_config.v3_cmd_handle_name      = v3_cmd_name;
        gs_config.v3_cmd_handle_level     = v3_cmd_level;
        gs_config.v3_cmd_handle_health    = v3_cmd_health;
        gs_config.v3_cmd_handle_max_health= v3_cmd_max_health;
        gs_config.v3_cmd_handle_gold      = v3_cmd_gold;
        gs_config.native_mode = native_mode;          // Path B: authoritative-server flow
        gs_config.use_embedded_bootstrap = use_embedded_bootstrap;
        gs_config.generator_config = generator_config; // Phase D1 allowlist
        gs_config.verbose_bunches     = verbose_bunches;
        gs_config.verbose_bunch_limit = verbose_bunch_limit;
        gs_config.verbose_bunch_log   = verbose_bunch_log;
        gs_config.verbose_bunch_start = verbose_bunch_start;
        // Session F: opt-in live-world pipeline (see --enable-live-world above).
        gs_config.enable_live_world         = enable_live_world;
        gs_config.live_world_replication_hz = live_world_hz;
        // Session G: byte production is always on when live-world is on;
        // actual sending is gated here.  Actor spawn is on by default,
        // toggleable off via --session-g-no-spawn.
        gs_config.session_g_send            = session_g_send;
        gs_config.session_g_spawn_actors    = !session_g_no_spawn;
        // (allow_variable_name / live_pc_spawn / live_pawn_spawn fields
        //  were all removed — patching-based paths are gone.)
        // A scheduled `!restart` ends the process the way SIGTERM does (the watcher thread below), with its own exit code.
        gs_config.request_shutdown = [](int exit_code) {
            g_exit_code.store(exit_code, std::memory_order_relaxed);
            g_shutdown_requested.store(true, std::memory_order_relaxed);
        };
        game_server = make_game_server(gs_config);
        // Link GameServer to XClient so proxy can dynamically activate relay.
        xclient_service.set_relay_callback([&game_server](const std::string& target) {
            return game_server->enable_relay(target);
        });
        // A deleted citizen leaves its node's count (idx 29).
        xclient_service.set_character_deleting_hook([&game_server](const std::string& id) {
            return game_server->character_deleting(id);
        });
        // A connection's name, class and appearance are read from the character its entry ticket named
        // (GameServer::profile_for, features/players/net/character_profile.h); the lobby hands out no "last played".
        if (local_game) {
            spdlog::warn("LOCAL-GAME mode: relay available on-demand via PlayReply intercept");
        }
        // The spawn worker restores its world as it starts: the operator's gather_spacing must be the factor it judges by, so the
        // table is read once, here, before anything starts (the poller polls from its own thread afterwards).
        if (native_mode && database) {
            live_rates = std::make_unique<aoc::live_rates::LiveRatesPoller>(*database);
            live_rates->read_rates_once();
            live_rates->enable_dynamic_tuning(aoc::util::resolve_runtime_directory("config"),
                                              data_path / "tuning-override.json",
                                              aoc::util::config_overlays());
        }
        if (!game_server->start()) {
            spdlog::warn("Failed to start UDP game server on port {} — "
                         "game client connections will time out", game_port);
        }
    } else {
        spdlog::info("DS mode: UDP GameServer disabled (external DS expected on {}:{})", game_ip, game_port);
    }

    // ── Structured logging ──────────────────────────────────────────────────
    // Opt-in: `--proxy-log` (auto-named) or `--proxy-log <path>`. Without it
    // no capture file is opened and the packet paths format nothing.
    if (proxy_log_opt->count() > 0) {
        if (proxy_log_path.empty()) {
            proxy_log_path = "logs/capture-" + log_ts + ".jsonl";
        }
        ProxyLogger::instance().open(proxy_log_path);
        spdlog::info("Structured packet log: {}", proxy_log_path);
    }

    if (!proxy_target.empty()) {
        std::string target_addr = proxy_target;
        // Add port if not specified
        if (target_addr.find(':') == std::string::npos) {
            target_addr += ":443";
        }

        spdlog::info("PROXY MODE: forwarding to {} (SNI: {})",
                     target_addr, proxy_sni);

        // Create TLS channel to real server
        grpc::SslCredentialsOptions ssl_opts;

        // Try to load CA bundle for upstream verification
        // gRPC C++ on Windows doesn't always use system CA store,
        // so we provide the CA chain explicitly.
        // Prefer windows_roots.pem (exported system roots) over amazon_ca_bundle.pem
        fs::path ca_bundle_path = fs::current_path() / "certs" / "windows_roots.pem";
        if (!fs::exists(ca_bundle_path)) {
            ca_bundle_path = fs::current_path() / "certs" / "amazon_ca_bundle.pem";
        }
        if (fs::exists(ca_bundle_path)) {
            ssl_opts.pem_root_certs = read_file_contents(ca_bundle_path.string());
            spdlog::info("Loaded upstream CA bundle: {} ({} bytes)",
                         ca_bundle_path.string(), ssl_opts.pem_root_certs.size());
        } else {
            spdlog::warn("No CA bundle found at {} — using gRPC defaults (may fail on Windows)",
                         ca_bundle_path.string());
        }
        auto channel_creds = grpc::SslCredentials(ssl_opts);

        grpc::ChannelArguments channel_args;
        // Override TLS hostname verification (since we connect by IP,
        // but the cert is for the domain name)
        channel_args.SetSslTargetNameOverride(proxy_sni);
        // Set HTTP/2 :authority header — CloudFront needs this to route
        // to the correct origin backend
        channel_args.SetString(GRPC_ARG_DEFAULT_AUTHORITY, proxy_sni);
        // Prepend Intrepid's user-agent token so the backend recognises us
        channel_args.SetString(GRPC_ARG_PRIMARY_USER_AGENT_STRING,
            "intrepidstudios/grpvn5248fhsjdbt3 grpc-dotnet/2.71.0 "
            "(.NET 9.0.10; CLR 9.0.10; net8.0; windows; x64)");
        // Keep connection alive
        channel_args.SetInt(GRPC_ARG_KEEPALIVE_TIME_MS, 10000);
        channel_args.SetInt(GRPC_ARG_KEEPALIVE_TIMEOUT_MS, 5000);
        channel_args.SetInt(GRPC_ARG_HTTP2_MAX_PINGS_WITHOUT_DATA, 0);

        auto proxy_channel = grpc::CreateCustomChannel(
            target_addr, channel_creds, channel_args);

        if (!proxy_channel) {
            spdlog::error("Failed to create proxy channel to {}", target_addr);
            return 1;
        }

        // Try to establish connection and log state
        spdlog::info("Testing upstream connectivity to {}...", target_addr);
        auto initial_state = proxy_channel->GetState(true);  // true = try to connect
        spdlog::info("Channel initial state: {}", (int)initial_state);

        auto deadline = std::chrono::system_clock::now() + std::chrono::seconds(10);
        bool connected = proxy_channel->WaitForConnected(deadline);
        auto final_state = proxy_channel->GetState(false);
        if (connected) {
            spdlog::info("Upstream channel CONNECTED (state={})", (int)final_state);
        } else {
            spdlog::warn("Upstream channel NOT connected after 10s (state={})", (int)final_state);
            spdlog::warn("State codes: 0=IDLE, 1=CONNECTING, 2=READY, 3=TRANSIENT_FAILURE, 4=SHUTDOWN");
            spdlog::warn("Will proceed anyway — RPCs may fail until connection is established");
        }

        // Enable proxy on ALL services (except Launcher, which stays local)
        auth_service.set_proxy_channel(proxy_channel);
        xclient_service.set_proxy_channel(proxy_channel);
        spdlog::info("Proxy channel shared across Auth, Tether, XClient");
    }

    // ── Build and start gRPC server (main: TLS on port 443) ───────────────
    std::string listen_addr = "0.0.0.0:" + std::to_string(grpc_port);

    grpc::EnableDefaultHealthCheckService(true);
    grpc::reflection::InitProtoReflectionServerBuilderPlugin();

    grpc::ServerBuilder builder;
    builder.AddListeningPort(listen_addr, credentials);
    builder.RegisterService(&auth_service);
    builder.RegisterService(&launcher_service);
    builder.RegisterService(&xclient_service);
    if (tunnel_service) builder.RegisterService(tunnel_service.get());

    // Set max message sizes (some messages can be large)
    builder.SetMaxReceiveMessageSize(64 * 1024 * 1024);  // 64 MB
    builder.SetMaxSendMessageSize(64 * 1024 * 1024);

    // Register logging interceptor to see ALL incoming requests
    std::vector<std::unique_ptr<grpc::experimental::ServerInterceptorFactoryInterface>> interceptors;
    interceptors.push_back(std::make_unique<LoggingInterceptorFactory>());
    builder.experimental().SetInterceptorCreators(std::move(interceptors));

    g_server = builder.BuildAndStart();
    if (!g_server) {
        spdlog::error("Failed to start gRPC server on {}", listen_addr);
        return 1;
    }

    spdlog::info("gRPC server listening on {} (TLS: Auth, Launcher, XClient)", listen_addr);

    spdlog::info("Game server target: {}:{}", game_ip, game_port);
    spdlog::info("");
    spdlog::info("Services registered:");
    spdlog::info("  - ics_auth.AuthService {}",
                 auth_service.is_proxy_mode() ? "[PROXY]" : "[EMULATION]");
    spdlog::info("  - ics_launcher.LauncherService [EMULATION]");
    spdlog::info("  - TetherService (UDP:19021) [standalone tether_server.exe]");
    spdlog::info("  - ics_xclient.XClientService {}",
                 xclient_service.is_proxy_mode() ? "[PROXY]" : "[EMULATION]");
    if (game_server) {
        spdlog::info("  - GameServer (UDP:{}) [{}]{}",
                     game_port,
                     // native_mode is what actually drives the emit pipeline;
                     // a loaded replay file only means plan rows may splice
                     // from it.  Reporting "REPLAY" for a --native run made the
                     // status line contradict the mode the server was in.
                     game_server->is_relay_mode() ? "RELAY" :
                     (native_mode ? (replay_file.empty() ? "NATIVE"
                                                         : "NATIVE+replay-splice")
                                  : (!replay_file.empty() ? "REPLAY"
                                                          : "EMULATION")),
                     game_server->is_relay_mode() ? " \u2192 " + udp_proxy_target :
                     (!replay_file.empty() ? " \u2190 " + replay_file : ""));
        if (local_game)
            spdlog::warn("  - LOCAL-GAME: UDP handled by emulator (no relay to real game server)");
    } else {
        spdlog::info("  - GameServer: DISABLED (--ds mode, external DS on {}:{})", game_ip, game_port);
    }
    spdlog::info("");
    if (xclient_service.is_proxy_mode()) {
        spdlog::warn(">>> PROXY MODE ACTIVE: Auth+Tether+XClient forwarded to real server <<<");
        spdlog::warn(">>> Launcher remains emulated locally (returns local game paths) <<<");
    }
    // The Prometheus endpoint (features/metrics): off unless AOC_METRICS_PORT names a port. A bind failure costs the endpoint, never the game.
    std::unique_ptr<aoc::metrics::MetricsEndpoint> metrics;
    if (const uint32_t metrics_port = aoc::config::dev_settings::uint("AOC_METRICS_PORT"); metrics_port != 0) {
        const std::string metrics_bind = aoc::config::dev_settings::text("AOC_METRICS_BIND");
        metrics = std::make_unique<aoc::metrics::MetricsEndpoint>();
        if (metrics->start(metrics_bind, metrics_port) > 0) {
            spdlog::info("[Metrics] GET http://{}:{}/metrics", metrics_bind, metrics_port);
        } else {
            spdlog::error("[Metrics] cannot listen on {}:{}; the server runs without the endpoint", metrics_bind, metrics_port);
            metrics.reset();
        }
    }
    // The bug report endpoint (features/bug_reports): the client's Sentry plugin posts the Report Bug window's envelopes
    // here, off unless AOC_BUG_REPORT_PORT names a port: a row, and the Discord notice. Destroyed in reverse order on
    // the way out: the ingest (with its worker) first, so nothing files into a gone inbox.
    std::unique_ptr<aoc::storage::pg::BugReportStore> bug_report_store;
    std::unique_ptr<aoc::bug_reports::BugReportInbox> bug_report_inbox;
    std::unique_ptr<aoc::bug_reports::BugReportIngest> bug_reports;
    if (const uint32_t port = aoc::config::dev_settings::uint("AOC_BUG_REPORT_PORT"); port != 0 && database) {
        const std::string bind = aoc::config::dev_settings::text("AOC_BUG_REPORT_BIND");
        bug_report_store = std::make_unique<aoc::storage::pg::BugReportStore>(*database);
        bug_report_inbox = std::make_unique<aoc::bug_reports::BugReportInbox>(*bug_report_store);
        bug_reports = std::make_unique<aoc::bug_reports::BugReportIngest>(
            [inbox = bug_report_inbox.get()](const std::string& who, const std::string& account_id,
                                             const aoc::bug_reports::BugReport& report) { inbox->file(who, account_id, report); });
        if (bug_reports->start(bind, port) > 0) {
            spdlog::info("[BugReport] POST http://{}:{}/api/1/envelope/ (the client's Sentry DSN: http://aoc@<host>:{}/1)", bind, port, port);
        } else {
            spdlog::error("[BugReport] cannot listen on {}:{}; the server runs without the endpoint", bind, port);
            bug_reports.reset();
        }
    }
    // The live rates (features/live_rates): the operator's factors in world.live_rates, read every few seconds (the first read was
    // made before the game server started). Native mode only, so the replay path stays as captured.
    if (native_mode && database && !live_rates)  // DS mode has no game server above, so no early read: the poll's own first one
        live_rates = std::make_unique<aoc::live_rates::LiveRatesPoller>(*database);
    if (live_rates) live_rates->start();
    spdlog::info("Press Ctrl+C to stop the server.");

    // ── Signal handling ─────────────────────────────────────────────────────
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);

    // The signal handler only raises a flag; do the real shutdown here, on a
    // normal thread, where taking mutexes and logging is legal.
    std::thread shutdown_watcher([] {
        // glibc keeps the pages the loaders free -- world.json's 92 MB DOM
        // and its 185k candidate rows, the Blueprint DOMs, the combat
        // catalogs' -- and they are freed over the first half minute, as the
        // worker and combat threads boot lazily, so no single point after
        // start() sees them all. Handing them back every 30 s costs a few ms
        // and keeps RSS near what is in use: 982 MB after boot, 628 MB a
        // minute later, measured 2026-10-10 (docs/server-memory.md).
        int ticks = 0;
        while (!g_shutdown_requested.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
#if defined(__GLIBC__)
            if (++ticks % 300 == 0) malloc_trim(0);
#endif
        }
        if (const int code = g_exit_code.load(std::memory_order_relaxed))
            spdlog::info("Restart requested (exit code {}), shutting down...", code);
        else
            spdlog::info("Received signal {}, shutting down...",
                         g_shutdown_signal.load(std::memory_order_relaxed));
        // With a deadline, not without one. A bare Shutdown() waits for every
        // in-flight RPC to return, and the XClient services hold a stream open
        // for as long as a player is connected -- so a logged-in player made
        // the server ignore SIGTERM entirely and only SIGKILL ended it, which
        // is the one way this server can lose state it has not written yet.
        if (g_server) g_server->Shutdown(std::chrono::system_clock::now() + kShutdownGrace);
    });

    // Wait until shutdown
    g_server->Wait();

    // Release the watcher if Wait() returned for any other reason.
    g_shutdown_requested.store(true, std::memory_order_relaxed);
    shutdown_watcher.join();
    metrics.reset();   // the listener stops before the game does

    // Clean shutdown
    if (game_server) game_server->stop();

    // log_udp() no longer flushes per line: close flushes the capture.
    ProxyLogger::instance().close();
    spdlog::info("Server stopped.");
    return g_exit_code.load(std::memory_order_relaxed);
}
