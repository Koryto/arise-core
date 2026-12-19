// Holds the bodies moved out of dev_settings.h.
// The header's own file comment explains the thing.
#include "config/dev_settings.h"

#include <spdlog/spdlog.h>

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <stdexcept>

namespace aoc::config::dev_settings {

// clang-format off
constexpr Entry kEntries[] = {
    // wire_journal.h, WireJournal::WireJournal() -- path to a JSONL
    // wire-block journal; empty/unset means off, the same as an unopenable
    // path already meant (fopen on "" fails and leaves the journal disabled
    // either way).
    { "AOC_WIRE_JOURNAL", Kind::String, "", "", 0, 0,
      "Path to a JSONL journal of every wire block this server sends, for wire_journal.py to decode.",
      "net", "[WireJournal]" },

    // game_server_gathering.inl, gathering_force_quality_test_only() --
    // test-only quality override for every item a harvest grants. 0 (unset
    // or invalid) means "use the normal roll"; the valid range is what
    // finish_gathering enforced. 0 is below min_value on purpose -- see the
    // default-is-always-valid note on Kind::UInt below.
    { "AOC_GATHERING_FORCE_QUALITY", Kind::UInt, "0", "", 1, 1000,
      "Test-only: force every harvested item's quality (1-1000; 0 = off).",
      "gathering", "[Gathering]" },

    // game_server_abilities.inl, probe_cooldown() -- a non-empty value turns
    // the cooldown-array probe on and names the ability record to probe,
    // falling back to General_Unstuck when it does not resolve. Unlike every
    // other String switch here, an explicitly-empty value is indistinguishable
    // from unset -- see docs/dev-settings.md.
    { "AOC_COOLDOWN_PROBE", Kind::String, "", "", 0, 0,
      "Ability record name to probe cooldown-array timing for; a non-empty value enables the probe (default record: General_Unstuck).",
      "abilities", "[Probe]" },

    // foliage_cells.inl, foliage_reopen_mode() -- live probe over which of
    // four reopen shapes a dormant, dirty foliage cell uses; only the first
    // character is read, case-insensitively.
    { "AOC_FOLIAGE_REOPEN_MODE", Kind::Choice, "a", "a|b|c|d", 0, 0,
      "Live probe: how a dormant, dirty foliage cell reopens (a-d).",
      "gathering", "[Foliage]" },

    // game_server_gathering.inl, commit_gathering -- an axe harvest of a foliage tree is paid when the client's last
    // swing lands (world/gathering/gathering_montage.h), 0.3-0.9 s past Duration; set, it is paid at Duration as
    // retail does, and the tree falls at 80-90 % of the bar.
    { "AOC_AXE_LAST_HIT_OFF", Kind::Bool, "0", "", 0, 0,
      "Pay an axe harvest at Duration as retail (the tree falls before the bar is full) instead of at the last swing.",
      "gathering", "[Gathering]" },

    // game_server_gathering.inl, handle_foliage_interaction -- every decoded 945 is answered with its FoliageData start
    // or retail's 175 (world/gathering/harvest_interrupt.h FoliageRequestReply), so a refused harvest the client already
    // began never leaves it gathering until a relog. On develop's code (c532b8592) every refusal sends its own 175 and
    // marks the 945 answered, whatever the switch says. Set, the guard sends nothing for a way out that answered nothing
    // (a throw, such as one out of the inventory load), and a 945 that does not decode gets no 175 either.
    { "AOC_GATHER_REFUSAL_175_OFF", Kind::Bool, "0", "", 0, 0,
      "Send no 175 for a 945 whose handling answered nothing (a throw) or that does not decode: that client stays gathering until a relog. The refusals that send their own 175 still send it.",
      "gathering", "[Gathering]" },

    // foliage_cells.inl, foliage_cell_reopen_now (called from finish_gathering) -- a harvest that empties its instance
    // reopens that one cell in the same combat tick, so the Empty item follows the FoliageData reset as retail's does
    // (coconut pkt 1080 -> 1082). Set, the depletion waits for the cells' own cadence again.
    { "AOC_GATHER_DEPLETION_SAME_TICK_OFF", Kind::Bool, "0", "", 0, 0,
      "Send a harvest's depletion on the foliage cells' own cadence (up to a population tick later) instead of reopening the emptied cell in the combat tick that paid it.",
      "gathering", "[Gathering]" },

    // game_server.cpp, initialize_gatherable_spawns -> GatherableSpawnApplier::set_lean_with_ground -- a spawner's rare
    // on a Basalt or Granite rock opens with its up axis on the landscape's normal (world/gathering/ground_lean.h), as
    // retail's does; that the lean is the host rock's own is INFERRED. Set, every rare opens upright again.
    { "AOC_GATHERABLE_GROUND_TILT_OFF", Kind::Bool, "0", "", 0, 0,
      "Open every spawner rare upright (pitch and roll 0) instead of leaning a rare on a Basalt or Granite rock with the landscape under it.",
      "gathering", "[Gatherable]" },

    // game_server.cpp, initialize_gatherable_spawns -> GatherableSpawnApplier::set_lean_with_floors -- such a rare
    // whose rock stands off the landscape, on a cliff's or a rock mesh's floor, opens with its up axis on that floor's
    // normal (world/gathering/ground_lean.h floor_lean_pyr_deg), as retail's does; that the lean is the host rock's
    // own is INFERRED. Set, those rares open upright again; the landscape's lean stays.
    { "AOC_GATHERABLE_FLOOR_TILT_OFF", Kind::Bool, "0", "", 0, 0,
      "Open a spawner rare whose Basalt or Granite rock stands on a cliff or rock mesh upright instead of leaning it with that structure's floor.",
      "gathering", "[Gatherable]" },

    // game_server.cpp, initialize_gatherable_spawns -> GatherableSpawnService::set_floor_spread -- under the retail floor
    // (gather_retail_floor) a node asked past its place's band takes the farthest of 8 free stones from its kind's own
    // nodes, and a cluster's members stay inside the band (world/gathering/dynamic_gathering.h "Retail floor"). Set, the
    // stone is drawn uniformly and the members follow the centre past the band, as before.
    { "AOC_GATHER_FLOOR_SPREAD_OFF", Kind::Bool, "0", "", 0, 0,
      "Place the retail floor's nodes past the band on a uniformly drawn stone (clumped where the pool is dense) instead of the farthest of 8 from the kind's own nodes.",
      "gathering", "[GatherableSpawns]" },

    // game_server.cpp, handle_skill_purchase -- what the server does when the design data is against a purchase
    // (abilities/skill_purchase_rules.h: a node's level, a second choice in a slot, a node to buy first).
    { "AOC_SKILL_PURCHASE_CHECK", Kind::Choice, "enforce", "off|log|enforce", 0, 0,
      "Skill purchases the design data is against: off = not looked at, log = bought and named in the log, enforce (the default) = refused.",
      "abilities", "[Skills]" },

    // game_server.cpp, loadout_for -- which abilities a character knows (abilities/ability_loadout.h Rules). playtest:
    // every active of the class plus the tree, what every class was played with since 2026-09-27; a refunded or
    // never-bought skill stays usable from the bar. retail: the skill ranks held (the automatic ranks of the level and
    // what was bought), the granted General actives -- the retail Bard login's KnownAbilities (docs/abilities.md).
    // Both know the drawn weapon set's basic attack alone (R4-2; AOC_DRAWN_SET_ATTACK_OFF below). Read once; set in
    // /etc/arise/game.env.
    { "AOC_ABILITY_RULES", Kind::Choice, "playtest", "playtest|retail", 0, 0,
      "Which abilities a character knows: playtest = every class active, retail = the skill ranks held (a refunded skill is gone).",
      "abilities", "[Abilities]" },

    // game_server.cpp, loadout_for and send_known_abilities -- R4-2's off switch (docs/abilities.md "Only the drawn set's
    // attack is known"). Unset, KnownAbilities names the drawn weapon set's basic attack alone under either
    // AOC_ABILITY_RULES, as retail's does, and the login's first one is built after the skill line drew the set. Set to
    // 1, playtest knows both worn sets' attacks whichever is drawn again (AbilityLoadout::KnownAttacks::BothSets) and the
    // login builds from the character as it stood before the skill line, as before R4-2; retail keeps the drawn set's
    // attack. RecordsToLoad holds both sets' either way. An _OFF switch: a Bool defaults to "0". Read once.
    { "AOC_DRAWN_SET_ATTACK_OFF", Kind::Bool, "0", "", 0, 0,
      "1 = playtest knows both weapon sets' basic attacks again, as before R4-2 (default: the drawn set's alone, as retail).",
      "abilities", "[Abilities]" },

    // certifications.inl, certification_choice() -> features/professions/data/certification_rules.h promotion(): whether a
    // trainer's promotion keeps to the tiers' MaximumAllowable (Apprentice 5, Journeyman 4, Master 3, Grandmaster 2
    // professions at that tier or higher, design/profession-certifications.json). Read once; set in /etc/arise/game.env.
    { "AOC_CERTIFICATION_CAPS", Kind::Choice, "retail", "retail|off", 0, 0,
      "How many professions may hold a tier: retail = MaximumAllowable (Journeyman 4 ...), off = every profession may climb to Grandmaster.",
      "professions", "[Certification]" },

    // net/game_server/artisan_xp.inl processing_speed_on -> start_processing_job's Time factor (processing_jobs.inl, the starting places)
    // and game_server.cpp station_craft() -> features/crafting/net/processing_jobs.h ProcessingJobs::set_processing_speed (the
    // town and plot benches): a processing job's Duration (docs/crafting.md "Processing Speed"). retail: BaseDuration x
    // Quantity x the recipe's Artisan_Processing_<Prof>_Time on the crafter's sheet at the queue -- the ProcessingTime curve
    // at the general + the profession's Processing Speed rating; 54 is 2.6 % off --, as retail's. off: BaseDuration x
    // Quantity, as before the fix. Choice, not Bool: an unset Bool reads 0, and this is on by default. Read once; set in
    // /etc/arise/game.env.
    { "AOC_PROCESSING_SPEED", Kind::Choice, "retail", "retail|off", 0, 0,
      "A processing job's time: retail = shortened by the crafter's Processing Speed ratings at the queue, as retail does; off = BaseDuration x Quantity, as before.",
      "professions", "[Craft]" },

    // net/game_server/artisan_xp.inl bench_processing_ratings_on -> game_server.cpp station_craft() ->
    // features/crafting/net/processing_jobs.h ProcessingJobs::set_processing_ratings: whether a town's or a plot's
    // processing job -- every station of Apprentice or higher stands there -- rolls the crafter's Processing Quantity and
    // Rarity (Artisan_Processing_<Prof>_Quantity and _Rarity, the recipe's QuantityFormula and QualityFormula) as the
    // starting places' Novice stations already roll them (docs/crafting.md "Processing ratings at every station"). retail:
    // every item of a job draws once for an upgrade to the next band and once for an extra item, develop's rule (INFERRED,
    // 9fe12b877). off: no extra item and no upgrade at a bench, as before the fix. Choice, not Bool: on by default. Read
    // once; set in /etc/arise/game.env.
    { "AOC_BENCH_PROCESSING_RATINGS", Kind::Choice, "retail", "retail|off", 0, 0,
      "A town's or plot's processing job: retail = rolls the crafter's Processing Quantity and Rarity (extra items, upgrades) as the starting places do; off = neither, as before.",
      "professions", "[Processing]" },

    // loot_piles.inl, loot_pile_has_loot_probe() -- probe over the ground
    // LootPile's bHasLoot bit; retail's own capture sends 0 at open.
    // item_givers.inl, item_givers_start -- the "Quartermaster: ..." store kinds of config/item-givers.json open
    // retail's PTR_ONLY testing vendors (#158, docs/trading.md "Testing vendors"). They are for the test phase: 0 at
    // launch, and a stored Quartermaster no longer stands, !placegiver refuses the kinds (the rows stay for !givers
    // and !removegiver). Read once at start; set in /etc/arise/game.env.
    { "AOC_TESTING_VENDORS", Kind::Bool, "1", "", 0, 0,
      "The Quartermaster testing vendors (retail's PTR_ONLY stores, free goods, the 250 000-gold chest) stand; 0 at launch.",
      "vendors", "[ItemGivers]" },

    { "AOC_LOOTPILE_HAS_LOOT", Kind::Bool, "0", "", 0, 0,
      "Probe: send bHasLoot=1 on a ground LootPile open instead of retail's observed 0.",
      "loot", "[LootPile]" },

    // game_server_inventory.inl, loot_toast_merge_enabled() -- whether Add
    // events for the same (item, quality) collapse onto one loot toast.
    { "AOC_LOOT_TOAST_MERGE", Kind::Bool, "0", "", 0, 0,
      "Merge Add events for the same (item, quality) onto one loot toast instead of one per grant.",
      "loot", "[Loot]" },

    // loot_piles.inl, spawn_loot_pile() -- how long a freshly minted ground
    // LootPile (a harvest's leftovers that no bag could take) stays up
    // unclaimed before it despawns. Emulator policy, not retail's: no
    // capture runs a pile's lifetime out (docs/gathering-wire.md "Q4,
    // lifetime"), so the default is LootPile::kDefaultExpirySeconds.
    { "AOC_LOOT_PILE_SECONDS", Kind::UInt, "300", "", 10, 86400,
      "Emulator policy: seconds an unclaimed ground loot pile (a harvest's overflow) stays before it despawns (10-86400).",
      "loot", "[LootPile]" },

    // mob_loot.inl, party_loot_rolls_on(); game_server_combat.cpp, credit_kill -- turns OFF the group Need / Greed / Pass
    // on a party's kill (a Bool is off unless set to 1, so the switch is the negative: the roll is on by default). The wire
    // and the flow are retail's (Liffy, Sower; docs/mob-drops.md "Party loot"); the number's range, ties, who is offered the
    // roll and what an all-pass leaves are INFERRED. Set to 1: every kill's corpse is its owner's alone, as before. Read per kill.
    { "AOC_PARTY_LOOT_ROLLS_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to turn off the party's Need/Greed/Pass roll over its kill's loot (default: on; off, the round-robin owner's alone, as before).",
      "loot", "[Loot]" },
    // loot_piles.inl, loot_pile_lifetime_seconds() -- how long a killed
    // player's ash pile (LootPileKind::Player) stays up: the project owner's
    // rule of 2026-10-31, "piles last 1 hour" (docs/player-death-ashes.md).
    // An ordinary ground pile keeps AOC_LOOT_PILE_SECONDS above.
    { "AOC_PLAYER_PILE_SECONDS", Kind::UInt, "3600", "", 10, 86400,
      "Owner's rule: seconds a killed player's ash pile stays before it despawns (10-86400); an ordinary ground pile keeps AOC_LOOT_PILE_SECONDS.",
      "loot", "[LootPile]" },

    // features/players/net/player_ashes.cpp -> players::plan_death_loss
    // (docs/player-death-ashes.md, R3): percentage of held Glint destroyed on
    // death (0-100) and percentage dropped into the ash pile (0-100, clamped
    // to 100 - destroy_pct); the remainder stays in the player's bags (50 % by
    // default, matching R4 materials).
    { "AOC_GLINT_DEATH_DESTROY_PERCENT", Kind::UInt, "25", "", 0, 100,
      "Owner's rule: percentage of held Glint destroyed on player death (0-100); defaults to 25 %.",
      "loot", "[Ashes]" },
    { "AOC_GLINT_DEATH_DROP_PERCENT", Kind::UInt, "25", "", 0, 100,
      "Owner's rule: percentage of held Glint dropped into the ash pile on player death (0-100, clamped to 100 - destroy); defaults to 25 %, leaving 50 % in bags.",
      "loot", "[Ashes]" },

    // tether_service.h, handle_open_session() -- hold the open_session
    // reply back by this many milliseconds; 0 or unset sends immediately.
    { "AOC_TETHER_REPLY_DELAY_MS", Kind::UInt, "0", "", 0, 0xFFFFFFFFu,
      "Delay the tether open_session reply by this many milliseconds (0 = no delay).",
      "tether", "[Tether]" },

    // tether_service.h, handle_open_session() -- diagnostic that skips the
    // seq=1 open_session reply entirely.
    { "AOC_TETHER_SKIP_REPLY", Kind::Bool, "0", "", 0, 0,
      "Diagnostic: skip sending the tether open_session seq=1 reply.",
      "tether", "[Tether]" },

    // world/leveling_types.h, parse_certification_overrides() --
    // game_server_gathering.inl's effective_certification() reads this once
    // and both the field-5 send and the gathering certification gate route
    // through it, so client and server agree on the same tier. Test-only:
    // a real tier comes from a certification trainer's promotion (docs/gathering-wire.md
    // "Promotion and demotion"); this reports a higher one without it.
    { "AOC_CERT_OVERRIDE", Kind::String, "", "", 0, 0,
      "Test-only: comma-separated Profession:Tier pairs, e.g. \"LevelingTypeDef_Miner:Apprentice\" or the short form \"Miner:Apprentice\" (the LevelingTypeDef_ prefix is optional), reporting a higher certification tier than Novice for the named professions. Profession names are design/leveling-types.json's \"name\" field.",
      "gathering", "[Gathering]" },

    // main.cpp, config/quiet_log_tags.h -- the bracketed tags whose info and
    // debug lines stay off stdout and the log file (the GM tool's feed keeps
    // them). Set it empty to write every line.
    { "AOC_LOG_QUIET_TAGS", Kind::String, "Combat,Event,RemotePlayers,Timing,Ability,NodeSummary,Gain,Pet,C>S-RPC", "", 0, 0,
      "Comma-separated log tags whose info and debug lines are not written to stdout or the log file (warnings and errors always are; the GM log feed sees all). Empty: every line.",
      "net", "[Log]" },

    // reliable_trace.h, reliable_trace::enabled() -- one info line per
    // RELIABLE bunch sent (game_server_send.inl,
    // scan_outgoing_packet_chseq) and one per loss report received
    // (game_server.h, resend_lost_bunches), for chasing a hole in a
    // channel's reliable sequence. See docs/open-defects.md "Hunting: a
    // wild-creature grant reaches the bag only after a relog".
    { "AOC_RELIABLE_TRACE", Kind::Bool, "0", "", 0, 0,
      "Log one line per RELIABLE bunch sent and each loss report received, for chasing a stalled reliable channel.",
      "net", "[ReliableTrace]" },

    { "AOC_VENDOR_TAX_PUSH", Kind::Bool, "0", "", 0, 0,
      "Experiment: answer vendor tax details requests and push the node tax table after a vendor or trader open.",
      "net", "[NodeTaxes]" },
    // net/game_server/vendors.inl buy_from_vendor -> world/vendor_catalog.h VendorPricing::Cart::to_treasury -- whether the node tax
    // of a cart paid in Money is credited to the vendor node's treasury in the purchase's transaction (docs/node-taxes.md
    // "Treasury"; retail's ECoffersChangedReason names RevenueVendorPurchase, the amount is INFERRED). 0: the buyer still pays the
    // tax and the treasury gets nothing, as before. Read at each purchase (cached for the process, as every switch).
    { "AOC_VENDOR_TAX_TREASURY", Kind::Bool, "1", "", 0, 0,
      "1: a vendor purchase's node tax goes to the vendor node's treasury; 0: the tax is charged and goes nowhere, as before.",
      "trade", "[Vendor]" },

    // world/gathering_tuning.h, GatheringTuning::load() -- where this
    // server's own gathering-roll tuning file lives (docs/gathering-wire.md
    // "Rarity"). Not read by anything yet; registered so a future settings
    // panel can find and edit it. config/gathering-tuning.json is the real
    // default this server ships, off by default (retail).
    { "AOC_GATHERING_TUNING", Kind::String, "config/gathering-tuning.json", "", 0, 0,
      "Path to the gathering roll's own tuning file (rarity_quality_floor and any future knob); a future settings panel edits this to point elsewhere.",
      "gathering", "[Gathering]" },

    // items/items_tuning.h, ItemsTuning::load() -- this server's own item deviations from retail
    // (docs/inventory-domain.md "Runes stack per rarity tier"). Read once when the design catalogs
    // load (native mode); config/items-tuning.json ships the owner's rune rule ON.
    { "AOC_ITEMS_TUNING", Kind::String, "config/items-tuning.json", "", 0, 0,
      "Path to the items' own tuning file (stack_by_rarity: the listed runes stack per rarity tier); a future settings panel edits this to point elsewhere.",
      "items", "[Items]" },

    // features/inventory/net/game_server_inventory.cpp, restore_equipment --
    // once per login, before historical preparation. Apply is private-copy
    // testing only; live stays off pending Gregory's separate approval.
    { "AOC_ITEM_BAG_REPAIR", Kind::Choice, "off", "off|report|apply", 0, 0,
      "Login bag repair: off = unchanged, report = plan only, apply = persist planned moves (explicit private-copy testing only).",
      "items", "[ItemBagRepair]" },

    // features/plots/data/plots_tuning.h, PlotsTuning::load() -- this server's own plot-phase
    // tuning file (protocol notes, "The lead's decisions").
    // Read once in GameServer::start() (native mode); config/plots-tuning.json
    // is the real default this server ships, off by default (retail).
    { "AOC_PLOTS_TUNING", Kind::String, "config/plots-tuning.json", "", 0, 0,
      "Path to the plots' own tuning file (phase_duration_scale: multiplies newly started plot phase durations, 1.0 = retail); a future settings panel edits this to point elsewhere.",
      "plots", "[Plots]" },

    // features/anticheat/data/anticheat_tuning.h, AnticheatTuning::load() -- the limits the server holds a client to
    // (docs/anticheat.md). Read once in GameServer::start() (native mode); config/anticheat.json ships them enforcing
    // (the movement judge and the oversize-datagram drop log only), and a missing file is the same defaults.
    { "AOC_ANTICHEAT_TUNING", Kind::String, "config/anticheat.json", "", 0, 0,
      "Path to the anti-cheat limits file (call budget, datagram size, chat rate, reach, foliage state, ability aim and branch timing, revive, movement judge); a future settings panel edits this to point elsewhere.",
      "anticheat", "[Anticheat]" },

    // world/creature_ai_tuning.h, CreatureAiTuning::load() -- this server's
    // own creature AI switches (docs/creature-ai.md): grounded chase, trail
    // chase, 3D reach, evade, leash along footsteps, heals. Read once in
    // GameServer::start(); config/creature-ai.json ships every switch ON,
    // and a missing file is the same defaults.
    { "AOC_CREATURE_AI_TUNING", Kind::String, "config/creature-ai.json", "", 0, 0,
      "Path to the creature AI switches (grounded chase, trail chase, 3D reach, evade, heals); a future settings panel edits this to point elsewhere.",
      "npc", "[Movement]" },
    // npc_attacks.cpp apply_npc_spawn_effects() and npc_movement.cpp walk_to_leash_point() -- set to 1, a creature
    // tree's own spawn and leash self effects (design/creature-ai-records.json `spawn_effects`, `leash_effects`; the
    // generator's W37/W42) are not put on: Skla'Risha stands without her 9 carapace stacks, as before. Cached on first
    // read, like every switch. An _OFF switch: on as shipped.
    { "AOC_TREE_SELF_EFFECTS_OFF", Kind::Bool, "0", "", 0, 0,
      "1 puts none of a creature tree's own spawn and leash self effects on it (Skla'Risha's carapace); unset, they go on.",
      "npc", "[Combat]" },

    // Registered ahead of its own call site: a gatherable actor's respawn
    // timer override, replacing GatherableActorDef::override_respawn_duration
    // (world/gathering.h) once the actor-path harvest flow itself is wired
    // (docs/gathering-wire.md "Actor-Pfad (GatherableActor)", still
    // unimplemented). Not read anywhere yet.
    { "AOC_GATHERABLE_RESPAWN_SECONDS", Kind::UInt, "0", "", 1, 86400,
      "UNVERIFIED test-only: override a gatherable actor's respawn timer in seconds (1-86400; 0 = use the def's own override_respawn_duration).",
      "gathering", "[Gathering]" },

    // devtools/dev_tools.h, DevTools::start_if_enabled -- the runtime half of
    // the dev-tools gate (docs/dev-settings.md, docs/gm-mode.md "Dev tools"):
    // a build compiled with the CMake option AOC_DEV_TOOLS still runs none of
    // src/devtools/ (no command inbox read, no server_status.json written)
    // unless the instance is started with this set to 1. Off by default, so a
    // dev build started without it behaves like a live one.
    // net/game_server/monster_population.inl -- how far a population creature is opened on a connection: 0 keeps
    // world.json's own `visibility_radius_cm` (250 m); defaults to 110 m, matching player relevancy.
    // net/game_server/monster_population.inl, `player_radius_cm` -- how far another player (its body, its pet, its zones)
    // is opened on a connection: 0 keeps the world objects' radius (world.json's 250 m); retail's is 110 m.
    // features/relevancy/data/relevancy_tiers.h -- the radii stepped by the combat loop's load, matching players and
    // creatures at Balanced (110 m), Performance (80 m), and UltraPerformance (60 m) while passes run over budget, and
    // back. Off: the fixed radii (AOC_PLAYER_RADIUS_CM, _POPULATION_).
    { "AOC_RELEVANCY_TIERS", Kind::Bool, "0", "", 0, 0,
      "Step the player and creature radii with the combat loop's load (Balanced 110 m, Performance 80 m, UltraPerformance 60 m for both). Off = fixed radii.",
      "population", "[Relevancy]" },

    // net/game_server/monster_population.cpp, scale_population_level -- a dynamically levelled world row on no node's
    // layout takes its curve at the level of the node whose ZOI holds its point (#1837, INFERRED owner). Off: base.
    { "AOC_DYNAMIC_LEVEL_BY_ZOI_OFF", Kind::Bool, "0", "", 0, 0,
      "Leave a dynamically levelled world row on no node's layout at its rolled level instead of adding its curve at the level of the node whose ZOI holds it.",
      "population", "[Population]" },

    { "AOC_PLAYER_RADIUS_CM", Kind::UInt, "11000", "", 0, 100000,
      "How far (cm) another player, its pet and its zones are opened on a connection: retail's relevancy, 11000, by default; 0 = the world objects' radius (250 m).",
      "population", "[RemotePlayers]" },

    { "AOC_POPULATION_RADIUS_CM", Kind::UInt, "11000", "", 0, 100000,
      "How far (cm) a population creature is opened on a connection: 11000 by default (matching players); 0 = world.json's own radius (250 m).",
      "population", "[Population]" },
    // net/test_player.h, TestPlayer::set_most_bots -- how many player bots may be logged in at once: 8, as before,
    // unless a load test (`!bot swarm`) asks for more. The bots are dev tools; a live build has none to log in.
    { "AOC_TEST_BOTS_MAX", Kind::UInt, "8", "", 8, 2000,
      "How many player bots (!bot login, !bot swarm) may be logged in at once: 8 for testing one player on another, up to 2000 for a load test.",
      "devtools", "[Bot]" },

    // util/tick_workers.h -- how many threads serve the combat loop's per-connection phases beside the combat thread
    // (so far the gatherable nodes' views, net/gathering/gatherable_actors.cpp, and the other players' bodies: the
    // structure pass and the movement updates, features/players/net/remote_players.cpp). 0: none, every phase on the
    // combat thread as before.
    { "AOC_TICK_WORKERS", Kind::UInt, "0", "", 0, 16,
      "Threads that serve the combat loop's per-connection phases (the gatherable nodes' views, the foliage cells', the other players' bodies and the creatures' notice scan so far) beside the combat thread: 0 = none, as before.",
      "net", "[GameServer]" },

    { "AOC_DEV_TOOLS", Kind::Bool, "0", "", 0, 0,
      "Dev instance: run the dev tools compiled into this build (GM command inbox, server_status.json). Off = behaves like a live build.",
      "devtools", "[DevTools]" },

    // devtools/dev_tools.h, DevTools::start_if_enabled -- the dev API's ceiling
    // (devtools/console/dev_api.h): the highest access the console's ops are
    // answered at. On a dev instance (AOC_DEV_TOOLS=1) admin by default; read
    // on an instance without the dev tools starts the inbox and the status
    // file for read ops alone (a live server the dev team's viewers read).
    { "AOC_DEV_API", Kind::Choice, "admin", "read|write|admin", 0, 0,
      "Dev API: the highest op access answered (read, write, admin). Without AOC_DEV_TOOLS, read alone starts a read-only dev API.",
      "devtools", "[DevTools]" },

    // game_server.cpp start() -> devtools/live/live_door.h (docs/live-dev-api-design.md) -- a live build's dev API
    // (CMake AOC_DEV_API_LIVE): the door opens only while its key file exists; none of these four is needed on the
    // live VM. The key file's path, relative to the working directory unless absolute; empty = the default,
    // terrain/verra-nav/.devapi/key.
    { "AOC_DEV_API_LIVE_KEY", Kind::String, "", "", 0, 0,
      "Live dev API: the key file whose presence opens the door (default terrain/verra-nav/.devapi/key under the working directory).",
      "devtools", "[DevApiLive]" },
    { "AOC_DEV_API_LIVE_PORT", Kind::UInt, "18095", "", 1, 65535,
      "Live dev API: the TCP port of the loopback door (1-65535).",
      "devtools", "[DevApiLive]" },
    // The address it binds: anything but 127.0.0.1, ::1 or localhost is refused unless the next switch is set too.
    { "AOC_DEV_API_LIVE_BIND", Kind::String, "127.0.0.1", "", 0, 0,
      "Live dev API: the address the door binds (loopback only unless AOC_DEV_API_LIVE_ALLOW_REMOTE=1).",
      "devtools", "[DevApiLive]" },
    { "AOC_DEV_API_LIVE_ALLOW_REMOTE", Kind::Bool, "0", "", 0, 0,
      "Live dev API: let AOC_DEV_API_LIVE_BIND name a non-loopback address. On the live VM only for the edge's dev-tool forward, firewalled to it.",
      "devtools", "[DevApiLive]" },

    // net/game_server/game_server_receive.inl, feed_fall() and feed_mount_fall() -- set to 1, no fall is followed
    // and none costs health, a ridden mount's included (docs/fall-damage.md). Retail prices every fall
    // (GameStatProfile's FallDamageFormula); this server rebuilds the fall from the client's own moves, so the switch
    // is there to stop a false landing without a build. An _OFF switch: a Bool defaults to "0", so what is on as
    // shipped is named by its off state. config/mount-stats.json `falls` turns off the mounts' alone.
    { "AOC_FALL_DAMAGE_OFF", Kind::Bool, "0", "", 0, 0,
      "1 turns fall damage off: no fall is followed and none costs health, a ridden mount's included (default: a fall costs what retail's FallDamage formula says).",
      "abilities", "[Fall]" },

    // features/players/net/game_server_breath.cpp, GameServer::breath_service() -- set to 1, no character's head is
    // watched for water: nothing is sent on PlayerInfo handles 60 and 61 and General_Drowning is never granted
    // (docs/breath.md). The head-under-water line (57.6 cm over the position) and the 1 s rate of handle 61 are
    // INFERRED, so the switch is there to stop a false drowning without a build. An _OFF switch: a Bool defaults to
    // "0", so what is on as shipped is named by its off state. Read once per process.
    { "AOC_BREATH_OFF", Kind::Bool, "0", "", 0, 0,
      "1 turns underwater breath off: nothing is sent on PlayerInfo handles 60 and 61 and General_Drowning is never granted (default: a head under water drains a 30 s reserve, and an empty one drowns).",
      "abilities", "[Breath]" },

    // features/players/net/game_server_env_hits.cpp, GameServer::tick_env_hits -- set to 1, design/env-hit-volumes.json is
    // not loaded: no lava burns and no kill floor kills (docs/env-hit-volumes.md). The volumes, their hits and their clocks
    // are retail's (SEEN); the amount (the magnitude's Damage term times MagicalMitigation) is INFERRED, so the switch stops a
    // wrong death without a build. An _OFF switch: on as shipped. Read once per process.
    { "AOC_ENV_HIT_OFF", Kind::Bool, "0", "", 0, 0,
      "1 turns the world's hit volumes off: lava and the kill floors under Befallen Forge hurt nobody (default: each Env_Hit_Volume_C lands its hit every TickInterval on the characters it touches).",
      "abilities", "[EnvHit]" },

    // net/game_server/game_server.cpp, GameServer::park_relog_effects / restore_parked_effects -> world/parked_effects.h,
    // net/effect_engine.cpp EffectEngine::put_back -- the effects whose record sets bPersistsRelog (SEEN, CacheDB: every
    // meal, drink, elixir and scroll) are parked when the character leaves the world and put back on at its next login
    // (docs/persistence.md "Effects across a relog"). runs: their clocks run on while the character is away (INFERRED from
    // FPersistedEffect keeping StartTime and Duration with no logout time). paused: they keep what they had left at the
    // logout. off: nothing is parked and a relog takes them all off, as before the fix. Read once, at the first departure.
    { "AOC_RELOG_EFFECTS", Kind::Choice, "runs", "runs|paused|off", 0, 0,
      "Buffs kept over a relog (meals, drinks, elixirs, scrolls): runs = back on at login, their clocks having run while away (inferred retail); paused = back with the time they had left; off = lost at a relog, as before.",
      "abilities", "[Effects]" },

    // net/game_server/game_server.cpp, GameServer::effects -> net/effect_engine.cpp, EffectEngine::visit_hit_removals --
    // set to 1, a dispel by category (Cleric_Purify's IsDebuff filter, Summoner_Shear_Dispel's IsBuff one; no record
    // named, abilities/dispel_hits.h) takes whatever its filter passes again, internal cooldowns (*_ICD), endless entries
    // and summoning sickness included. This remains a legacy inferred category guard; bDispellable is now exported
    // and used directly by Mystic. An _OFF switch: on as shipped. Read once, so it takes a restart.
    { "AOC_DISPEL_GUARD_OFF", Kind::Bool, "0", "", 0, 0,
      "1 lets Purify and Shear take internal cooldowns, endless entries and summoning sickness again (default: the legacy category guard leaves them).",
      "abilities", "[Combat]" },

    // net/game_server/game_server_abilities.inl, move_running_cast() -- a cast Divine Infusion (or Accelerative)
    // completes has its use receipt moved with the rest of its schedule (abilities/use_receipt.h `moved_with_cast`), so
    // a roll after the completion finds the cast consumed and no longer playing (docs/abilities.md "Cancelling a
    // cast"). Set to 1, the receipt stays where `remember_use` put it, as before: a roll before the cast's old
    // consumption notify gives a completed branchless cast's price and charge back. Read once per process. An _OFF
    // switch: a Bool defaults to "0", so what is on as shipped is named by its off state.
    { "AOC_DIVINE_INFUSION_RECEIPT_OFF", Kind::Bool, "0", "", 0, 0,
      "1 leaves a completed cast's use receipt on its old clock (default: Divine Infusion's completion moves it, so a roll after it gives nothing back).",
      "abilities", "[Combat]" },

    // net/character/position_writer.h -- seconds between two flushes of the
    // position writer, which stores every character's latest position in one
    // statement off the game lock. Audit finding 1 and S2
    // (2026-10-02-perf-audit): the per-mover upsert under client_mu_ it
    // replaces. Logout, teardown and teleport are not delayed by it.
    { "AOC_POSITION_FLUSH_INTERVAL_S", Kind::UInt, "5", "", 1, 3600,
      "Seconds between two flushes of the position writer (a crash loses at most this much walking; logout always flushes).",
      "net", "[Position]" },

    // Structured operator history, written by a worker outside the game lock. Relative paths live under --data-dir,
    // so the shipped game's existing write sandbox already permits the default. Seven-day expiry is fixed.
    { "AOC_CHAT_ARCHIVE_DIR", Kind::String, "chat-history", "", 0, 0,
      "Chat JSONL archive directory under the runtime data directory (an absolute path is allowed); off disables persistence.",
      "chat", "[ChatArchive]" },
    { "AOC_CHAT_ARCHIVE_MB", Kind::UInt, "512", "", 8, 8192,
      "Maximum MiB of saved chat; oldest segments are removed at this budget or after seven days. Live chat never scans these files.",
      "chat", "[ChatArchive]" },

    // features/players/net/say_routing.h, say_listeners; game_server_console.inl, handle_chat_message --
    // how far a SAY line carries to other players. OUR choice, not retail's: retail's say range is in no dump
    // or capture (docs/remote-players.md, "Chat"). 5000 cm = 50 m.
    { "AOC_SAY_RADIUS_CM", Kind::UInt, "5000", "", 100, 1000000,
      "How far a SAY line carries to other players, in centimetres (our choice, retail's range is unknown).",
      "chat", "[Chat]" },

    // features/players/net/chat_routing.h, route_chat; game_server_console.inl, handle_chat_message --
    // how far a SHOUT line carries to other players. OUR choice, in no source: the SDK has an EGameConstant
    // APOC_MAX_SHOUT_RANGE (98, read through ABaseCharacter::GetGameConstant as a float,
    // client type layout) but the constant's value is in no source.
    // 15000 cm = 150 m.
    { "AOC_SHOUT_RADIUS_CM", Kind::UInt, "15000", "", 100, 1000000,
      "How far a SHOUT line carries to other players, in centimetres (our choice, no source gives retail's range).",
      "chat", "[Chat]" },

    // features/players/net/chat_routing.h, route_chat (RollRouting); features/gm_tools/net/gm_chat_runtime.inl,
    // deliver_player_chat -- a /roll line (ROLL_RANDOM 131, "Rolled: 57 [1 - 100]", the number the CLIENT drew: SEEN in the
    // exe, features/players/net/chat_roll.h). server: the server draws the number in the client's range and sends that line to
    // the roller, everyone in SAY range and the roller's party or raid (who retail shows a roll to is INFERRED); relay: the
    // client's own line to the same players; off: the roller's echo only, as before. Read per line.
    { "AOC_CHAT_ROLL", Kind::Choice, "server", "server|relay|off", 0, 0,
      "/roll: server = the server draws the number and the line reaches SAY range plus the party; relay = the client's number, same players; off = the roller alone, as before.",
      "chat", "[Chat]" },

    // features/players/net/remote_players.h, RemotePlayers::nudge_weapons; game_server.h, combat_loop --
    // turns OFF the flip and set-back of another player's weapon set ten seconds after its open (a Bool is off
    // unless set to 1, so the switch is the negative: the nudge is on by default). The own pawn's
    // hand only followed a CHANGE of bIsUsingRangedWeapon made after the client built the mesh
    // (docs/held-items-wire.md, "Which set is drawn at login"); whether a remote proxy needs the same is open
    // (docs/remote-players.md, "Held weapons").
    // features/players/net/remote_players.h, RemotePlayers::floor_base; game_server.h, combat_loop -- turns OFF the floor
    // every other-player open and movement update names (ReplicatedBasedMovement h23 BaseID + h28 MovementBase, retail's own
    // way, docs/remote-players.md "The floor base"); a Bool is off unless set to 1, so the switch is the negative: the floor
    // is named by default. For testing the open without one.
    { "AOC_REMOTE_FLOOR_BASE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to open and move other players without naming the floor they stand on (default: they name it).",
      "net", "[RemotePlayers]" },
    // features/players/net/remote_players.h, RemotePlayers::set_floor_ladder; game_server.cpp, combat_loop -- comma-
    // separated millisecond delays after a remote player open completes at which a stationary pawn gets a 1 cm
    // horizontal nudge + 250 ms return so its CMC runs FindFloor() once collision has streamed in (node towns without
    // a floor table, buildings, bridges, and post-teleport/grid-load world-partition streaming). Empty disables it.
    { "AOC_REMOTE_FLOOR_NUDGE_LADDER_MS", Kind::String, "1500,4000,10000", "", 0, 0,
      "Comma-separated ms delays after a remote player open to send a 1 cm floor-settle nudge pair for stationary pawns (empty = off).",
      "net", "[RemotePlayers]" },
    // net/game_server/pvp.cpp, GameServer::refresh_ship_alignment; ship_views.cpp -- turns OFF sending a ship's AlignmentComponent
    // again while it is open (#1784): when its owner's alignments change (the PvP flag, party, guild, events), when the ship
    // goes into or out of a lawless zone, and to a viewer once its parts went. Its open always carries the lists as they stand
    // when it rises (retail's shape, pkt2669). INFERRED: no capture re-sends a ship's container, so it has a switch (cached:
    // a restart applies it). An _OFF switch: on as shipped.
    { "AOC_SHIP_ALIGNMENT_REFRESH_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to stop re-sending an open ship's alignments (its owner's PvP flag, party and guild, a lawless zone's Combatant); the ship keeps the lists it rose with (default: they follow live).",
      "net", "[Boat]" },
    // net/game_server/ship_views.inl, GameServer::sync_ship_parts -- turns OFF the fish tanks and radar of another player's
    // Corsair (open_boat_attachments' actors, opened on population channels of their own once the ship's parts went,
    // docs/boats.md 4.12); the hull and its helmsman are shown either way. INFERRED as the rest of the ship views, so it has
    // a switch: a viewer's client that misbehaves on them is stopped without taking the ship away. An _OFF switch: on as shipped.
    { "AOC_SHIP_VIEW_PARTS_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to show other players' Corsairs without their fish tanks and radar, the hull alone (default: the tanks and radar are shown).",
      "net", "[Boat]" },
    // net/game_server/ship_views.inl, GameServer::sync_ship_views -- turns OFF showing another player's boat by its own
    // place: by default an afloat boat in range is shown whether or not the viewer is shown its owner, as retail's
    // BP_NavalVehicleBase culls it by its own NetCullDistanceSquared (6.25e8; docs/boats.md 4.12, #800), and its helm seats
    // the owner only for a viewer shown the owner. Set to 1, a boat is shown only while its owner is, as before. INFERRED
    // (no second client's capture of a boat), so it has a switch. An _OFF switch: on as shipped.
    { "AOC_SHIP_VIEW_OWN_PLACE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to show other players' boats only while their owner is shown (default: a boat is shown by its own place).",
      "net", "[Boat]" },
    // net/game_server/ship_views.inl, GameServer::sync_ship_views; net/boats/ship_view.h, ship_view_radius -- turns OFF the
    // keep radius of another player's ship: a view is opened within the world-object radius and, by default, kept until
    // 1.25 times it, the radius RemotePlayers keeps the owner's body to. Set to 1, it closes at the open radius as before,
    // which leaves the helmsman's body standing on the water where the ship was last shown between the two radii.
    { "AOC_SHIP_VIEW_KEEP_RADIUS_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to close other players' ships at the radius they open at (default: kept to 1.25 times it, as far as their owner's body is kept).",
      "net", "[Boat]" },
    // net/game_server/boats.inl, GameServer::deck_move / ride_deck -- turns OFF the walk on a ship's deck: by default a based
    // move on a part of a ship that is out is put in the world (the ship's place plus the offset under its facing), answered,
    // a mount's on the mount's channel, and the players who see the walker are told the place on the deck (docs/boats.md 4.6,
    // 4.12 "On the deck"). Set to 1, a deck move is read for its input and dropped, never answered, as before. INFERRED (no
    // second client's capture of a ship, checks C1-C3 in docs/boats.md section 11), so it has a switch. An _OFF switch: on as
    // shipped. Read on every based move that is no lift's.
    { "AOC_SHIP_DECK_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to drop a move on a ship's deck unanswered, as before (default: the player walks the deck, is answered and is shown on it).",
      "net", "[Boat]" },
    // net/game_server/boats.inl, GameServer::note_departing_deck / deck_login_position -- turns OFF the login on a ship's
    // deck: by default a character that leaves the world standing on a ship that is out (or at its helm) logs in within
    // logout_despawn_ms on that deck, where the ship lies then, instead of at its last grounded checkpoint, the shore it
    // sailed from (docs/boats.md 4.13 "Relog at sea"). Retail's rule is not known, so it has a switch. An _OFF switch: on
    // as shipped. Read at every departure and login.
    { "AOC_SHIP_DECK_RELOG_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to log a character that left on a ship's deck in at its last grounded checkpoint, the shore, as before (default: back on the deck while the ship is out).",
      "net", "[Position]" },
    // net/game_server/ship_views.inl, GameServer::tick_ship_relays / sync_ship_views; net/boats/ship_view.h, ship_relay_step --
    // turns OFF the relay of another player's ship: by default the helmsman's moves are relayed to every viewer that holds the
    // ship, unreliably, every 67 ms at the ship's own velocity and move clock, as a driven wagon's are, and the heartbeat
    // settles it once, reliably, when the relay goes idle (docs/boats.md 4.12 "Movement"). Set to 1, the heartbeat's reliable
    // update at velocity 0 alone moves it, every 200 ms on the world clock, as before. INFERRED for a ship (check C4 in
    // docs/boats.md section 11), so it has a switch. An _OFF switch: on as shipped. Read every combat pass in native mode.
    { "AOC_SHIP_RELAY_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to move other players' ships by the heartbeat's reliable update alone, every 200 ms, as before (default: the helmsman's moves are relayed every 67 ms).",
      "net", "[Boat]" },
    { "AOC_REMOTE_WEAPON_NUDGE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to skip the nudge: by default, ten seconds after another player's body is opened its weapon set is flipped and set back so the hand is filled (the own pawn needed it).",
      "net", "[RemotePlayers]" },
    // features/players/net/remote_players.h, RemotePlayers::level_up_views; game_server.cpp, combat_loop -- turns OFF the
    // level-up aura on the views other players hold of a character (BroadcastPlayLevelUpEffects, field 91 of their
    // APlayerPawn_C) and keeps the owner's own, which retail sends. The fan-out rests on the SDK's NetMulticast flag alone
    // (no capture shows a viewer receiving it, docs/remote-players.md "Level-up effect"), so it has its own switch: a
    // viewer's client that misbehaves on it can be stopped without taking the aura away from the player who levelled.
    // config/crafting.json's level_up_effects switches both off. A Bool is off unless set to 1: the views get it by default.
    { "AOC_REMOTE_LEVEL_UP_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to send the level-up aura to the player who levelled only, not to the other players who see them (default: they see it too).",
      "net", "[RemotePlayers]" },
    // features/players/net/remote_players.h, RemotePlayers::appearance_views; game_server.cpp, combat_loop -- turns OFF the
    // worn-gear resend to the views other players hold of a character (Character Appearance's AppearanceIDs, h3, after a
    // crate is delivered, armor changes or a helmet is hidden; docs/remote-players.md "Worn gear"). Off, every open, a reopen
    // too, draws the look read at first sight until the subject leaves, as before. A Bool is off unless set to 1: told by default.
    { "AOC_REMOTE_APPEARANCE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to stop resending a character's worn gear (a crate on the back, armor) to the other players who already see them (default: they see each change).",
      "net", "[RemotePlayers]" },
    // features/players/data/dev_observer_disguise.h, RemotePlayers::dev_observer_disguise; game_server.cpp, combat_loop --
    // turns OFF the observer-only Common +0 gear disguise for developer accounts (`commands.dev`) while their <DEV> tag is off
    // (docs/gm-tag-replication.md "Developer observer disguise"). Never applies to plain GMs (!gm) or regular players.
    { "AOC_DEV_OBSERVER_DISGUISE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to stop disguising hidden developer characters' observer-facing set-bonus buffs, enchantment glow, and vitals as Common +0 when <DEV> is off (default: on for !dev accounts only).",
      "net", "[RemotePlayers]" },

    // net/connection/inbound_queue.h; game_server.cpp, start() and run_loop -- read once at start. A Bool is off unless set
    // to 1, so the switch is the negative and the queue is on by default.
    { "AOC_RECEIVE_QUEUE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to handle the game socket's datagrams on the receive thread again, as before the inbound queue (default: the receive thread only reads and queues, the combat thread handles them between its passes). Native mode only; read at start.",
      "net", "[GameServer]" },
    // net/connection/udp_outbox.h; game_server.cpp, start() -- read once at start. Negative like the one above: the
    // outbox is on by default.
    { "AOC_SEND_QUEUE_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to send the game socket's datagrams directly from the thread that frames them again, one sendto each, as before the outbox (default: queued in call order and sent by the outbox's own thread, sendmmsg on Linux). Native mode only; read at start.",
      "net", "[GameServer]" },
    // main.cpp -- the game socket's UDP tunnel (secure-connections/PLAN.md 2.6; net/connection/udp_tunnel.h). Read once at
    // startup. A tunnel is accepted in both modes; the mode decides what happens to a plaintext datagram.
    { "AOC_UDP_TUNNEL", Kind::Choice, "allow", "allow|require|off", 0, 0,
      "allow: the game socket answers both tunnelled and plaintext clients (a plaintext sender is the local account and its entry ticket can be sniffed on the path). require: a datagram that is not a tunnel's is dropped and counted, PlayReply points the client at the launcher's loopback port, and a ticket is only honoured from its own account's tunnel. Production runs require. off: no tunnel table and no Tunnel/Open service (the launcher gets UNIMPLEMENTED and plays unencrypted), 0xA1 datagrams are not opened, everything travels in plaintext; the rollout stage before launcher 0.1.32, the first that sends its game token to Tunnel/Open, is out.",
      "net", "[Tunnel]" },
    // net/connection/udp_tunnel.h (UdpTunnels::kDefaultIdleTimeout) -- main.cpp, read once at startup. 300 s outlasts the
    // game host's nightly ~79 s uplink drop (#1675); at least two of the launcher's 15 s keepalives fit under the floor.
    { "AOC_UDP_TUNNEL_IDLE_S", Kind::UInt, "300", "", 30, 3600,
      "Seconds a UDP tunnel may stay silent (no authenticated datagram from the launcher, whose keepalive comes every 15 s) before the server forgets it. The launcher never opens a new one until Play is pressed in it again, so a network outage longer than this makes every later Play of that player fail. 300 outlasts the nightly ~79 s uplink drop; a forgotten tunnel of a player who quit holds its slot (of 4096, one per account) this long.",
      "net", "[Tunnel]" },

    // features/nodes/storage/node_experience_store.h -- seconds between two flushes of the node-experience writer, which
    // sums the grants per node and stores all of them in one statement off the game lock (docs/persistence.md "Node
    // experience"). The live total is cached, so levels and percents do not wait for it.
    { "AOC_NODE_XP_FLUSH_INTERVAL_S", Kind::UInt, "5", "", 1, 3600,
      "Seconds between two flushes of the node-experience writer (a crash loses at most this much node experience; shutdown always flushes).",
      "nodes", "[Nodes]" },

    // net/game_server/node_experience.inl -- this server's own factor on every node experience grant (a harvest's 28, a
    // catch's, a commission's and a story reward's node XP) and on the Node/PlayerNodeExperience line that says it. The
    // thresholds stay retail's (NodeExperience::kThresholds): at 100, Village is some 11,300 harvests instead of 1.13
    // million. Read once, at the first grant; the operator's live xp_node factor (world.live_rates, docs/dev-settings.md "Live rates")
    // multiplies it, so the effective rate is the product. In /etc/arise/game.env it survives a deploy, which replaces config/.
    { "AOC_NODE_XP_RATE", Kind::UInt, "1", "", 1, 1000,
      "Factor on every node experience grant and on the line that says it (1 = retail; the level thresholds stay retail's).",
      "nodes", "[Nodes]" },

    // net/game_server/game_server.cpp, combat_loop -> features/nodes/net/node_layout_replicators.cpp -- maximum fresh
    // ANodeLayoutReplicator opens per tick per connection (docs/node-layout-wire.md "World load settle"); 0 inherits
    // population_opens_per_tick_ (8). Defaults to 1 so multi-node opens spread across consecutive 100 ms ticks
    // nearest-first instead of stacking synchronous FlushAsyncLoading calls in one client frame. Read once.
    { "AOC_NODE_LAYOUT_OPENS_PER_TICK", Kind::UInt, "1", "", 0, 16,
      "Max fresh ANodeLayoutReplicator opens per tick per connection (1-16; 0 = use population_opens_per_tick_).",
      "nodes", "[NodeLayout]" },

    // net/game_server/game_server.cpp, start -> NodeLayoutReplicators::set_riding_force_open_cm -- distance (cm)
    // inside which a fresh open bypasses riding streaming-quiet deferral (docs/node-layout-wire.md "World load settle").
    // Nodes beyond this radius wait for PlayerTeleport::kStreamingQuiet while riding fast; 210000 disables deferral,
    // 0 waits for quiet at any distance. Read once at start.
    { "AOC_NODE_LAYOUT_RIDING_FORCE_OPEN_CM", Kind::UInt, "120000", "", 0, 210000,
      "Distance (cm) inside which a fresh ANodeLayoutReplicator open bypasses riding streaming-quiet deferral (210000 = off, 0 = always wait).",
      "nodes", "[NodeLayout]" },

    // features/drop_log/net/drop_log.h -- the drop log (docs/drop-log.md): every item a source creates, one row per stack, written by a thread of its own
    // in batches (migration 127). Read once, when the native server starts. AOC_DROP_LOG is a UInt 0-1 and not a Bool: an unset Bool resolves to "0", and
    // the log is on by default. It starts only where the database role may execute item.note_drops (tools/db/roles.sql), and says so when it does not.
    { "AOC_DROP_LOG", Kind::UInt, "1", "", 0, 1,
      "1: every item a kill, a harvest, a craft, a quest, a vendor or a GM creates is logged (item.drop_rolls, item.drop_items). 0: nothing is logged.",
      "drops", "[DropLog]" },
    { "AOC_DROP_LOG_FLUSH_INTERVAL_S", Kind::UInt, "10", "", 1, 3600,
      "Seconds between two writes of the drop log (a crash loses at most this much of it; shutdown always writes what is left).",
      "drops", "[DropLog]" },
    // item.note_drops takes at most 5000 rolls in one call (migration 127); 1000 is a fifth of that, a few hundred kilobytes of JSON.
    { "AOC_DROP_LOG_BATCH_ROWS", Kind::UInt, "1000", "", 1, 5000,
      "Most rolls one write of the drop log carries (the database function refuses more than 5000).",
      "drops", "[DropLog]" },
    { "AOC_DROP_LOG_QUEUE_ROWS", Kind::UInt, "50000", "", 1000, 1000000,
      "Rolls the drop log keeps waiting for the database; beyond that new ones are dropped and counted (50000 is about an hour of a busy server).",
      "drops", "[DropLog]" },
    { "AOC_DROP_LOG_RETENTION_DAYS", Kind::UInt, "30", "", 1, 365,
      "Days the drop log keeps rolls, stacks and expected rates; the writer purges older ones about once an hour.",
      "drops", "[DropLog]" },
    { "AOC_DROP_LOG_EXPECTED_SAMPLES", Kind::UInt, "1000", "", 0, 100000,
      "Rolls simulated per creature signature to work out what its tables promise (the expected rate beside the observed one). 0: no expected rates.",
      "drops", "[DropLog]" },

    // features/telemetry/net/telemetry.h -- the game telemetry (docs/telemetry.md): what happens in the game, tied to a character and an account, written by a thread of its
    // own in batches (migration 134). Read once, when the native server starts. Every family ships OFF: a family is on only where the operator set its switch to 1, and
    // it starts only where the database role may execute telemetry.note and telemetry.maintain (tools/db/roles.sql), and says so when it does not.
    { "AOC_TELEMETRY_COMBAT", Kind::UInt, "0", "", 0, 1,
      "1: kills, deaths and player kills are recorded (telemetry.kills, deaths, pvp_kills). 0: nothing of them.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_PROGRESSION", Kind::UInt, "0", "", 0, 1,
      "1: experience paid and progress (level-ups, certifications, quests, commissions, destinies, citizenship) is recorded (telemetry.xp, progress). 0: nothing of it.",
      "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_ACTIONS", Kind::UInt, "0", "", 0, 1,
      "1: the abilities a client triggers and the harvests are recorded (telemetry.ability_uses, harvests). 0: nothing of them.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_POSITIONS", Kind::UInt, "0", "", 0, 1,
      "1: a connected character's position every AOC_TELEMETRY_POSITION_INTERVAL_S seconds, and when it enters and leaves the world, are recorded (telemetry.positions, presence). 0: nothing of them.",
      "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_SUSPECTS", Kind::UInt, "0", "", 0, 1,
      "1: every [Suspect] report, also those the log's line limit leaves out, is recorded (telemetry.suspects). 0: nothing of them.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_POSITION_INTERVAL_S", Kind::UInt, "5", "", 1, 300,
      "Seconds between two position samples of a connected character (read by the 1 s pass that reaps idle connections, so a value of 1 samples every pass).",
      "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_FLUSH_INTERVAL_S", Kind::UInt, "10", "", 1, 3600,
      "Seconds between two writes of the telemetry (a crash loses at most this much of it; shutdown always writes what is left).", "telemetry", "[Telemetry]" },
    // telemetry.note takes at most 20000 rows in one call (migration 134); 5000 is a quarter of that.
    { "AOC_TELEMETRY_BATCH_ROWS", Kind::UInt, "5000", "", 1, 5000,
      "Most rows one write of the telemetry carries (the database function refuses more than 20000).", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_QUEUE_ROWS", Kind::UInt, "50000", "", 1000, 1000000,
      "Events the telemetry keeps waiting for the database; beyond that new ones are dropped and counted (about 470 bytes each: up to some 24 MB in the buffer and as much again with the writer while the database is away; nothing is reserved while no family is on).",
      "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_COMBAT_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps kills, deaths and player kills; the partitions past it are dropped about once an hour.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_PROGRESSION_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps experience paid and progress.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_SUSPECTS_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps [Suspect] reports (those of a deleted banned or suspended account stay until then).", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_ACTIONS_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps ability uses and harvests.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_POSITIONS_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps position samples.", "telemetry", "[Telemetry]" },
    { "AOC_TELEMETRY_PRESENCE_RETENTION_DAYS", Kind::UInt, "365", "", 1, 3650,
      "Days the telemetry keeps the entries into and exits from the world (they are the positions family's, but kept as long as the privacy text says).",
      "telemetry", "[Telemetry]" },
    // The tablespace of the daily partitions telemetry.note and telemetry.maintain create (migration 134): the high-volume tables go on the big disk in production.
    { "AOC_TELEMETRY_TABLESPACE", Kind::String, "", "", 0, 0,
      "The Postgres tablespace the telemetry's DAILY partitions (positions, ability_uses, harvests: the bulk of the volume) are created in; the monthly tables stay in the default one. The role that owns the functions needs CREATE on it; a name the database does not have keeps the telemetry off. Empty: the default one.",
      "telemetry", "[Telemetry]" },

    // features/guilds/storage/guild_progress_store.h -- seconds between two flushes of the guild-progress writer, which stores every changed guild's
    // level, XP, skill points and capacity in one statement off the game lock (docs/persistence.md "Guild progression").
    { "AOC_GUILD_XP_FLUSH_INTERVAL_S", Kind::UInt, "5", "", 1, 3600,
      "Seconds between two flushes of the guild-progress writer (a crash loses at most this much guild XP; shutdown always flushes).",
      "guilds", "[Guild]" },

    // features/guilds/net/guild_service.h experience_callout -- after a guild XP grant (a Seal of Valor, a loot box's GuildActivity entry, `!guild xp`)
    // the one who earned it is told in chat, the client's Social/PlayerGuildExperience line (docs/guilds.md "Level, XP and skills"). Read once at
    // startup. UInt 0-1 like AOC_GUILD_BANK: an unset Bool resolves to "0", and the line is on by default.
    { "AOC_GUILD_XP_LINE", Kind::UInt, "1", "", 0, 1,
      "1: a guild XP grant tells the one who earned it in chat, \"You have earned N Experience for <guild>.\" 0: no line; the grant, the XP bar and the level-up line are unchanged.",
      "guilds", "[Guild]" },

    // features/guilds/data/guild_catalog.h cooldown_seconds -- how long a character that left or was kicked from a guild may not join or found one
    // (GuildCooldownDurationSeconds, retail 432000 s). Read once at startup. UInt 0-1 like AOC_GUILD_BANK: an unset Bool resolves to "0".
    { "AOC_GUILD_LEAVE_COOLDOWN", Kind::UInt, "1", "", 0, 1,
      "1: retail's guild cooldown after a leave or a kick (design/guilds.json cooldown_seconds). 0: none, a character may join or found a guild at once.",
      "guilds", "[Guild]" },

    // features/guilds/net/guild_bank_service.h -- the guild bank, which the client mod's `arise:bank:...` requests reach (docs/guilds.md
    // "Guild bank"). Read once at startup. UInt, not Bool: an unset Bool resolves to "0" (dev_settings.cpp resolve), and the bank is on by default.
    { "AOC_GUILD_BANK", Kind::UInt, "1", "", 0, 1,
      "1: every guild has a gold bank the client mod's requests deposit into and withdraw from, and a guild whose bank holds copper cannot be disbanded. 0: the mod's bank requests are answered `bank:error off`.",
      "guilds", "[GuildBank]" },
    // features/guilds/net/guild_bank_service.h, set_closes_at() -- the bank closes: until the deadline only withdrawals and reads work, from it on every request is `bank:error off`.
    // UInt up to 2^32-1 (unix seconds, good until 2106). Read once at startup; only matters with AOC_GUILD_BANK=1.
    { "AOC_GUILD_BANK_CLOSES_AT", Kind::UInt, "0", "", 0, 0xFFFFFFFFu,
      "A UTC unix time. 0: the bank is not closing. Otherwise (with AOC_GUILD_BANK=1) before that time deposits, tax settings and the guild tax are refused (`bank:error off`) and withdrawals and reads work; from it on every request is `bank:error off`. Balances stay in the database.",
      "guilds", "[GuildBank]" },

    // features/commissions/net/mayor_commissions.h, open_board() -- F on a Mayoral commission board sends the 229 list and
    // then (this switch) the ordinary board window 190. The 229 alone opens the mayoral window: the client image's 229 handler
    // builds a UCommissionBoardMaster titled "Mayoral Commission Board" (docs/mayor-commissions.md "The Mayoral board"), so
    // the 190 is off by default and 1 adds it as a probe. Kept UInt (0-1) as it was introduced.
    // Read once at the first F; set it in the environment and restart.
    { "AOC_MAYORAL_BOARD_DIALOG", Kind::UInt, "0", "", 0, 1,
      "0: a Mayoral commission board's F sends the commission list (229) alone, which opens the mayoral window. 1: the ordinary board window (190) follows it (probe).",
      "commissions", "[MayorCommissions]" },
    // features/elections/net/mayor_elections.cpp, entry_end() via elections.inl -- what a running election's type-7 entry
    // carries in t10. The client shows t10 plus N days of its own record as the time remaining (protocol-ref; docs/mayor-elections.md
    // section 3): true-end sends the phase's end less N days, so the timer shows the true end; retail sends the end itself, the
    // bytes of f227 and f249, which by the client's own sum reads N days long. Read once, at start; it takes a restart.
    { "AOC_ELECTION_TIMER", Kind::Choice, "true-end", "true-end|retail", 0, 0,
      "A running mayoral election's timer: true-end = the client's time remaining reaches the phase's true end; retail = retail's bytes, which by the client's sum read N days long.",
      "nodes", "[Elections]" },
    // features/elections/net/mayor_elections.cpp, fill() via elections.inl -- what a 209's map08 carries during an election
    // (docs/mayor-elections.md section 3): own sends only the viewer's ballot, which Change Vote needs; retail sends every
    // ballot, the bytes of f227 and f249, which shows anyone reading the packets who voted for whom. Read once, at start; it
    // takes a restart.
    { "AOC_ELECTION_BALLOTS", Kind::Choice, "own", "own|retail", 0, 0,
      "A 209's ballots during a mayoral election: own = the viewer's ballot alone; retail = every voter's, retail's bytes, readable by anyone capturing packets.",
      "nodes", "[Elections]" },
    // features/elections/data/election_rules.h, ElectionSettings::test_cycle via elections.inl -- a private test server's whole
    // mayoral cycle in minutes (docs/mayor-elections.md section 9). 0 is off, and sits below min_value on purpose (the
    // default-is-always-valid note on Kind::UInt). Read once, at start; it takes a restart.
    { "AOC_ELECTION_TEST_SECONDS", Kind::UInt, "0", "", 10, 86400,
      "Test-only: registration, voting, the term and the wait before a first election each last this many seconds (10-86400; 0 = off), the results 5 s, and the calendar is ignored.",
      "nodes", "[Elections]" },
    // net/game_server/commissions.inl, commission_payee() -- a mayoral commission's Currency (design/commissions.json
    // reward.currency; docs/mayor-commissions.md "Currency"): the 229 card and the journal show what its tables pay the
    // player, and completing it pays that (scrip into the wallet, reputation onto the node's). Read once; restart.
    { "AOC_COMMISSION_CURRENCY", Kind::Choice, "retail", "retail|off", 0, 0,
      "retail: a mayoral commission's card and journal show its Currency (a citizen's reputation with the node, the settlement scrip) and completing it pays them. off: neither is shown nor paid.",
      "commissions", "[Commission]" },

    // features/commissions/net/mayor_node_boons.h -- whether a node boon a character holds is put on again when the node it stands
    // in, or its citizenship of that node, is no longer the one it was put on for, so that its SourceNode (and the group the client
    // shows it in, "<node> Boons") follows (docs/mayor-commissions.md "Node boons"). 0 leaves it standing as first put on, as
    // before. Read once, at start.
    { "AOC_NODE_BOON_REPUT", Kind::Bool, "1", "", 0, 0,
      "1: a node boon follows the node and the citizenship it is held for (taken off, and put on again at the next pass). 0: it stands as first put on.",
      "commissions", "[MayorBoons]" },
    // features/commissions/net/mayor_node_boons.h -- whether a node boon entry with CanBeAppliedGlobally (the citizen boons of
    // the mayoral commissions, two of the buildings') is held by the node's citizens outside its zone too, at
    // MinimumReputationRankForGlobalApplication (design/mayor-node-rewards.json "global", "global_min_rank"; #1894). 0: a boon
    // is held inside its node's zone only, as before. Read once, at start.
    { "AOC_NODE_BOON_GLOBAL", Kind::Bool, "1", "", 0, 0,
      "1: a citizen holds its node's global boons (CanBeAppliedGlobally) wherever it stands. 0: every boon is held inside its node's zone only.",
      "commissions", "[MayorBoons]" },
    // features/commissions/net/mayor_commissions.h, set_war_tokens -- a finished War Preparations (node reward MCOM_War_NodeReward,
    // whose WarDeclarationV2Id is GLB_WAR_EVT_TerritoryControl) gives its node one war token, stored (migration 134) and listed
    // in the node summary's AvailableWars (232; docs/mayor-commissions.md "War tokens"); at start the ones finished before this
    // server gave tokens get theirs, from their completed cooling entries (give_missing_war_tokens). One token a completion is
    // inferred, so 0 turns it off: none given (nor by !mayorcom ... wartoken), AvailableWars empty as before; stored tokens are
    // kept. Read once, at start, whether or not design/mayor-node-rewards.json loads.
    { "AOC_MAYOR_WAR_TOKENS", Kind::Bool, "1", "", 0, 0,
      "1: a finished War Preparations gives its node a Territory Control war token, listed in the node summary's AvailableWars (and, at start, one finished before tokens were given gets its own while its cooling is stored). 0: none given or listed.",
      "commissions", "[MayorCommissions]" },

    // features/accounts/net/auth_api.h, arise_auth_main.cpp -- the account API (docs/accounts.md, plan 3.4). The registration
    // mode is the fail-safe default: closed unless production says otherwise. account.registration.mode (the admin tool)
    // overrides it at run time with no restart; NULL there falls back to this value. The account cap is database-only.
    { "AOC_REGISTRATION", Kind::Choice, "closed", "open|invite|closed", 0, 0,
      "Who may register an account while account.registration.mode is NULL: open, invite (a code is needed) or closed. The admin tool's setting overrides it at run time.",
      "auth", "[Auth]" },
    // main.cpp, services/xclient/xclient_service.h, services/auth/auth_service.cpp -- who an XClient lobby stream may belong to
    // (docs/accounts.md "The game token"; features/accounts/net/game_token_resolver.h). Read once at startup.
    { "AOC_AUTH", Kind::Choice, "allow", "allow|require", 0, 0,
      "allow: a lobby stream without a valid game token is the development account (one warning per stream) and the emulated auth service answers as before. require: a stream without a valid game token is answered ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED and ended, the auth emulation refuses the same way, and the server refuses to start when its database role cannot execute account.resolve_game_token. Production runs require.",
      "auth", "[Auth]" },
    // features/accounts/net/game_token_resolver.cpp -- the gate before the database read of every game-token lookup of aoc_server
    // (lobby stream bind, ics_auth call, Play re-check), per peer address.
    { "AOC_AUTH_BIND_RATE_PER_MIN", Kind::UInt, "30", "", 1, 1000000,
      "Game-token lookups (one database read each) one peer address may cost aoc_server per minute; a peer over it is answered like a bad token, without a database access.",
      "auth", "[Auth]" },
    { "AOC_AUTH_BIND_BURST", Kind::UInt, "10", "", 1, 1000000,
      "How many game-token lookups one peer address may make at once before AOC_AUTH_BIND_RATE_PER_MIN paces it.",
      "auth", "[Auth]" },
    { "AOC_REGISTER_PER_IP_PER_HOUR", Kind::UInt, "3", "", 1, 1000000,
      "Sign-ups one client address (an IPv4 address, an IPv6 /64) may make per hour.",
      "auth", "[Auth]" },
    { "AOC_REGISTER_PER_HOUR", Kind::UInt, "60", "", 1, 1000000,
      "Sign-ups the whole service accepts per hour.",
      "auth", "[Auth]" },
    { "AOC_LOGIN_PER_IP_PER_MIN", Kind::UInt, "10", "", 1, 1000000,
      "Sign-in attempts one client address (an IPv4 address, an IPv6 /64) may make per minute; its IPv4 /24 or IPv6 /48 may make five times that (the same limits cover password changes).",
      "auth", "[Auth]" },
    { "AOC_LOGIN_PER_MIN", Kind::UInt, "600", "", 1, 10000000,
      "Sign-in attempts the whole service accepts per minute, every address together: the brake on the hashing CPU. Also covers password changes.",
      "auth", "[Auth]" },
    { "AOC_MAIL_PER_IP_PER_HOUR", Kind::UInt, "5", "", 1, 1000000,
      "Requests that can send an account mail (resend a verification link, request a password reset, add or change an address) one client address (an IPv4 address, an IPv6 /64) may make per hour. The database adds the rest: one address gets at most 3 mails of a kind an hour, and the service queues at most 300 an hour in all.",
      "auth", "[Auth]" },
    { "AOC_AUTH_HASH_CONCURRENCY", Kind::UInt, "2", "", 1, 2,
      "Password hashes arise_auth runs at once (19 MiB each); the same number more wait for a place, the rest get 503. Capped at 2 because hashing may use at most half of the 8 worker threads.",
      "auth", "[Auth]" },
    { "AOC_AUTH_ORIGIN", Kind::String, "https://project-arise.com", "", 0, 0,
      "The Origin a cookie-authenticated POST must carry (the site's own); no CORS header is ever sent.",
      "auth", "[Auth]" },
    // arise_auth_main.cpp -> features/accounts/net/auth_api.h (docs/accounts.md "The dev tool"): the https origin the team's
    // console is served on, which an unlocked session enters through a one-time ticket. Empty: /devtool/enter answers 503. The
    // authenticators' sealing key (AOC_TOTP_KEY) is an environment variable, not an entry here, which a settings panel would show.
    { "AOC_DEVTOOL_HOST", Kind::String, "", "", 0, 0,
      "arise_auth: the https origin of the team's console the website's dev tool hands over to; empty = the dev tool is off.",
      "auth", "[Auth]" },
    // arise_auth_main.cpp -> features/accounts/net/auth_api.h (docs/accounts.md "The TPM check (migration 121)"): the manufacturers' CA certificates an EK certificate must chain
    // to, one PEM file written by tools/tpm/fetch-tpm-roots.sh. Read once at startup. Empty or unreadable: every TPM check is unverified/no_roots (and arise_auth says so once).
    { "AOC_TPM_ROOTS", Kind::String, "", "", 0, 0,
      "arise_auth: path of the PEM file with the TPM manufacturers' CA certificates (tools/tpm/fetch-tpm-roots.sh); an EK certificate must chain to one. Empty or unreadable: every TPM check is unverified (no_roots).",
      "auth", "[Auth]" },
    { "AOC_AUTH_TRUSTED_PROXIES", Kind::String, "127.0.0.1,::1", "", 0, 0,
      "Comma-separated addresses of the proxies in front of arise_auth (the default is loopback: the edge Caddy on the same container). Only a request from one of them has its X-Forwarded-For believed (read from the right, skipping these); any other peer is the client itself. Exact addresses, no ranges.",
      "auth", "[Auth]" },
    { "AOC_AUTH_LAUNCHER_MIN", Kind::String, "0.0.0", "", 0, 0,
      "The oldest launcher version (X-Arise-Launcher) the API answers; an older one gets 426. Shown by /api/v1/status.",
      "auth", "[Auth]" },
    // arise_auth_main.cpp -> features/accounts/net/auth_api.cpp game_token (docs/accounts.md "Devices"). Read once at startup as the DEFAULT: an administrator's stored override (account.device_gate) wins and applies live. The rollout
    // order is off -> log (until every game token shows launcher=<min> machine=ok) -> require together with AOC_AUTH_LAUNCHER_MIN.
    { "AOC_AUTH_DEVICE", Kind::Choice, "off", "off|log|require", 0, 0,
      "What POST /api/v1/game/token asks of the launcher (the default; the admin console's override applies live). off: nothing. log: the launcher's version and whether it sent a machine id (X-Arise-Machine) go into the log line, never the value. require: a launcher of at least AOC_AUTH_LAUNCHER_MIN that sends a valid machine id, else 426 (no or old launcher) / 403 (no machine id). Only the game token is gated.",
      "auth", "[Auth]" },
    // arise_auth_main.cpp -> features/accounts/net/auth_api.cpp game_token (docs/client-integrity.md).
    // Safe rollout default is "log": logs every integrity report without refusing; "enforce" refuses non-staff game
    // tokens with missing/invalid reports, foreign_mods=allowed, changed/unknown_build game verdicts, or unpinned mod_sha256.
    { "AOC_AUTH_INTEGRITY", Kind::Choice, "log", "off|log|enforce", 0, 0,
      "Client integrity & mod enforcement on POST /api/v1/game/token: off = skip enforcement (still logs), log (default) = log report without refusing, enforce = refuse non-staff game tokens that fail integrity or mod hash.",
      "auth", "[Auth]" },
    // arise_auth_main.cpp -> features/accounts/net/auth_api.cpp game_token (docs/client-integrity.md).
    // Comma-separated allowed 64-hex client-mod payload SHA-256 hashes (rolling updates can list N-1 and N together).
    { "AOC_AUTH_MOD_SHA256", Kind::String, "", "", 0, 0,
      "Comma-separated allowed 64-hex client-mod payload SHA-256 hashes under AOC_AUTH_INTEGRITY=enforce (empty = accept any valid 64-hex mod_sha256).",
      "auth", "[Auth]" },
    // features/accounts/data/probation_rules.h, read by GameServer::start() (native mode with a database) and passed to account.probation_of as the defaults the
    // settings row (account.probation, the administrator's switch; the game server hears of a change on arise_probation) overrides at run time.
    { "AOC_PROBATION_HOURS", Kind::UInt, "10", "", 0, 1000,
      "Hours played that end an account's probation (together with AOC_PROBATION_AGE_HOURS). On probation an account cannot trade with players, buy or sell on the marketplace, or move goods into or out of a guild bank or storage. 0 turns probation off. The administrator's setting overrides it at run time.",
      "auth", "[Auth]" },
    { "AOC_PROBATION_AGE_HOURS", Kind::UInt, "24", "", 0, 8760,
      "Hours since registration that must also have passed before probation ends. The administrator's setting overrides it at run time.",
      "auth", "[Auth]" },
    { "AOC_PROBATION_DEVICE_HOURS", Kind::UInt, "0", "", 0, 1000,
      "Hours played that end the probation of an account linked to a banned device or banned account. 0: until a moderator clears it. The administrator's setting overrides it at run time.",
      "auth", "[Auth]" },
    { "AOC_AUTH_CLIENT_BUILDS", Kind::String, "", "", 0, 0,
      "Comma-separated game client builds /api/v1/status lists as supported (empty: none listed).",
      "auth", "[Auth]" },
    // features/caravans/net/caravan_master.h -- how many caravans one character may have stabled at one node (a purchase past it is refused with
    // EStabledVehicleErrorType::NoAvailableVehicleSlots' callout, docs/caravans-master.md D.3 and H.4). Retail's limit is not known. The default is the setting's own
    // ceiling, 16: the first live round of 2026-10-03 refused a second Buy at a node (the proposal was one per node) and the user's recollection is "multiple caravans
    // at a node", so the limit now only stops a runaway purchase loop. Set it to 1 for the old behaviour.
    { "AOC_STABLED_CARAVANS_PER_NODE", Kind::UInt, "16", "", 1, 16,
      "How many caravans one character may have stabled at one node (a purchase past it is refused; retail's own limit is not known, 16 is a generous cap).",
      "caravans", "[CaravanMaster]" },

    // main.cpp (metrics endpoint start) -> features/metrics/net/metrics_endpoint.h -- the TCP port of the Prometheus /metrics
    // endpoint. 0 (unset) means no endpoint at all; 0 is below min_value on purpose, the same pattern as
    // AOC_GATHERING_FORCE_QUALITY above (see the default-is-always-valid note on Kind::UInt below).
    { "AOC_METRICS_PORT", Kind::UInt, "0", "", 1, 65535,
      "TCP port of the Prometheus /metrics endpoint (1-65535; 0 = no endpoint).",
      "metrics", "[Metrics]" },

    // main.cpp (metrics endpoint start) -- the address the endpoint listens on. The endpoint has no authentication: on a
    // host with other networks, name the interface Prometheus reaches (features/metrics/README.md).
    { "AOC_METRICS_BIND", Kind::String, "0.0.0.0", "", 0, 0,
      "Address the /metrics endpoint binds to (default: every interface; the endpoint has no authentication).",
      "metrics", "[Metrics]" },

    // monster_population.inl, apply_population_platform_ground() -- set to 1, design/population-platform-ground.json
    // is not applied: the slots inside the typed node towns stand where their files put them, world.json's on the floor
    // of the hole the client cuts in the main landscape under each town (Sunhaven's, Azmaran's and Aithanahr's node
    // wilderness 19-63 m under their streets), and the server puts them on the floors of its two files, as before
    // (world/population_platform_ground.h). An _OFF switch: on as shipped.
    { "AOC_POPULATION_PLATFORM_GROUND_OFF", Kind::Bool, "0", "", 0, 0,
      "1 leaves the slots in the typed node towns where their files put them, under the town's own landscape; unset, they stand on it.",
      "population", "[Population]" },
    // monster_population.inl, apply_population_cave_ground() -- set to 1, design/population-cave-ground.json is not
    // applied: the Ursine Caves' slots whose spawner has no floor of the two files under it stand where world.json puts
    // them, on the hill, a mesh on it or a rock's top 20-112 m over the cave (Golbo Skinstrip 65 m, Arbiss,
    // Broodmother 47 m, Alecog, Eternal Guardian on a rock 24.5 m up), and the server puts them on the floors of its
    // two files, as before. The table's floor is the spawner's less its class's spawner offset (INFERRED;
    // design generator). An _OFF switch: on as shipped.
    // npc_movement.inl, warm_ground_near_players() -- set to 1, the structure collision is read only where a query first
    // reaches it, holding its lock (world/ground_warmer.h).
    { "AOC_GROUND_WARMER_OFF", Kind::Bool, "0", "", 0, 0,
      "1 stops reading the collision round the players ahead of their creatures; unset, it is read on a thread of its own.",
      "population", "[Movement]" },
    { "AOC_POPULATION_CAVE_GROUND_OFF", Kind::Bool, "0", "", 0, 0,
      "1 leaves the Ursine Caves' slots where world.json puts them, on the hill over the cave; unset, they stand on the cave's floor.",
      "population", "[Population]" },
    // monster_population.inl, apply_population_gates() -- set to 1, the population's retail gates (time of day,
    // node level; design/population-gates.json, docs/population-gates.md) hold nothing back and every imported
    // point stands around the clock and at every node level, as before. An _OFF switch, like
    // AOC_REMOTE_FLOOR_BASE_OFF: a Bool here defaults to "0", so what is on as shipped is named by its off state.
    { "AOC_POPULATION_GATES_OFF", Kind::Bool, "0", "", 0, 0,
      "1 stands every imported population point regardless of its retail filter (time of day, node level); unset, the gates hold.",
      "population", "[Population]" },
    // monster_population.inl, population_hour() -- the hour of day the gates are judged by while the world clock is
    // not engaged (config/world-time.json off, no GM !time): 0-23, noon as shipped, so the day-only points stand
    // and the night-only ones do not. With the world clock engaged the gates follow its hour.
    { "AOC_POPULATION_HOUR", Kind::UInt, "12", "", 0, 23,
      "Hour of day (0-23) the population gates are judged by while the world clock is not engaged.",
      "population", "[Population]" },
    // monster_population.inl, initialize_monster_population() -- set to 1, the node layouts' own population
    // (config/monsters/populations/node-layouts.json: each node's guards and townsfolk per settlement level and the
    // creature rings round it, design generator) is not placed, and the node towns stand as
    // before it was made: no guard, no townsfolk, no ring. An _OFF switch: on as shipped.
    { "AOC_NODE_LAYOUT_POPULATION_OFF", Kind::Bool, "0", "", 0, 0,
      "1 leaves out the node layouts' own population (guards, townsfolk, creature rings); unset, it stands under its node-level gates.",
      "population", "[Population]" },

    // main.cpp (bug report ingest start) -> features/bug_reports/net/bug_report_ingest.h -- the TCP port the client's
    // Sentry plugin posts the Report Bug window's envelopes to (docs/bug-reports.md). 0 (unset) means no endpoint.
    { "AOC_BUG_REPORT_PORT", Kind::UInt, "0", "", 1, 65535,
      "TCP port of the bug report (Sentry envelope) endpoint (1-65535; 0 = no endpoint).",
      "bug_reports", "[BugReport]" },
    { "AOC_BUG_REPORT_BIND", Kind::String, "0.0.0.0", "", 0, 0,
      "Address the bug report endpoint binds to (default: every interface; the endpoint has no authentication).",
      "bug_reports", "[BugReport]" },

    // warehouse.inl, warehouse() -> features/warehouse/net/warehouse_service.h (CargoLevel) -- where a town's Cargo tab, the crate storage of
    // the Storage Clerk's window (docs/warehouse.md section 1), opens. retail: where retail's data opens it -- a DefaultCrate settlement's
    // DefaultCargoTab from Village (CacheDB t351), so on this server's Crossroads towns (config/nodes.json minimum_level 1) there is none
    // until `!nodelevel <town> 3`. any: THIS SERVER'S OWN CHOICE, not retail's -- a crate tab whose one gate is the node's level opens at
    // every level. Read once, when the service is built; set back to retail, crates kept below Village stay stored but out of reach.
    { "AOC_WAREHOUSE_CARGO_LEVEL", Kind::Choice, "retail", "retail|any", 0, 0,
      "Where a town's Cargo (crate) storage opens: retail = Village and up, as retail's data says; any = at every node level (not retail).",
      "warehouse", "[Warehouse]" },
    // warehouse.inl, warehouse() -> features/warehouse/net/warehouse_service.h (CitizenRank) -- the rank a citizen's storage expansions
    // are judged at (docs/warehouse.md section 1; round 10, Bug 1). retail: the citizen's own ENodeReputationRank at the node, as retail's
    // data gates them (CacheDB t349/t351: Level3_Citizen Commoner+, Level4 Liege+, Level5 Noble+, Level6 Aristocrat; t217's perk list), so a
    // Peasant citizen (under 10000) gets the _Citizen tab alone. commoner: THIS SERVER'S RULE BEFORE THE FIX, not retail's -- a citizen counts
    // as at least a Commoner and also buys both Level3_Citizen entries. Read once, when the service is built; what was bought stays bought.
    { "AOC_WAREHOUSE_CITIZEN_RANK", Kind::Choice, "retail", "retail|commoner", 0, 0,
      "The rank a citizen's storage expansions are judged at: retail = its own reputation rank, as retail's data says; commoner = at least Commoner (not retail, the rule before round 10).",
      "warehouse", "[Warehouse]" },
    // warehouse.inl, warehouse() -> net/game_server/processing_warehouse.inl -- Claim to Warehouse at a processing station (docs/warehouse.md
    // "Claim to Warehouse"). retail: a processing station's F lists the station's node's warehouse for the connection, as retail's does (ranger
    // pkt110), so the claim dialog's Warehouse button unlocks when the goods fit. off: nothing is listed at a station, and Warehouse stays locked
    // ("Warehouse full or unavailable"), as before the fix; a claim the client sends anyway is still answered. Read once, when the service is built.
    { "AOC_PROCESSING_WAREHOUSE", Kind::Choice, "retail", "retail|off", 0, 0,
      "Claim to Warehouse at processing stations: retail = a station's F lists its node's warehouse, as retail does; off = nothing listed, Warehouse stays locked.",
      "warehouse", "[Warehouse]" },
    // warehouse.inl, warehouse() -> features/warehouse/net/warehouse_service.h (WarehouseService::set_deletes) -- a delete from the Storage Clerk's window (docs/warehouse.md
    // section 4, "Deleting"). retail: a Remove on a material tab, an item chunk or the crate tab deletes the stack, answered with retail's one Remove and its "Removed" toast;
    // a refused delete is not echoed. off: every Remove is refused and echoed, as before the fix (the client then shows the stack gone while the warehouse keeps it). Read once.
    { "AOC_WAREHOUSE_DELETE", Kind::Choice, "retail", "retail|off", 0, 0,
      "Deleting from the warehouse: retail = a delete removes the stack from the material tab, item chunk or crate tab, as retail does; off = deletes are refused (as before the fix).",
      "warehouse", "[Warehouse]" },
    // warehouse.inl, warehouse() -> features/warehouse/net/warehouse_service.h (WarehouseService::set_crate_guard) -- a crate's delete while the Caravan Master's window is open
    // (docs/warehouse.md section 6, "Deleting"). guarded: THE USER'S DECISION OF 2026-10-30, not retail's -- refused (the crate stays, the tab's payload goes again) while the
    // character's Caravan Master window is open, where a Pack Crates drag that does not land ends in "Delete <crate>?". retail: the crate is deleted whatever window is open, as
    // on retail by inference. No effect with AOC_WAREHOUSE_DELETE=off (no delete goes through then). Read once.
    { "AOC_WAREHOUSE_CRATE_DELETE", Kind::Choice, "guarded", "guarded|retail", 0, 0,
      "Deleting a crate from the warehouse's crate tab: guarded = refused while that character's Caravan Master window is open (the user's rule, not retail's); retail = deleted whatever window is open.",
      "warehouse", "[Warehouse]" },
    // net/game_server/marketplace.inl marketplace_start() -> features/marketplace/net/marketplace.h -- the settlement player
    // marketplace (docs/marketplace.md): the Marketplace Manager's InteractableComponent, F's window and its RPCs. off builds no
    // service: the Manager stands with no IC and 798-803 and 832 go to log_unhandled_rpc, as before the marketplace existed.
    // Read once, at start.
    { "AOC_MARKETPLACE", Kind::Choice, "on", "on|off", 0, 0,
      "The settlement player marketplace: on = the Marketplace Manager opens retail's marketplace window on F; off = he stands with no F, as before.",
      "trade", "[Marketplace]" },
    // features/marketplace/net/marketplace.h, MarketplaceProceeds -- how a seller is paid (docs/marketplace.md "Seller proceeds").
    // mail: retail's -- the price goes into a "Marketplace item sold at <node>" mail to the seller, in the purchase's own transaction
    // (docs/mail.md); with mail off or its store unreadable this run holds instead, never the purse silently. wallet: the full price
    // goes into the seller's purse in the purchase's own transaction, online or offline (a NON-RETAIL delivery of the retail amount,
    // the stand-in from before mail). hold: the sale is stored as owed (economy.marketplace_sales.paid_at null); a later `mail` run
    // mails every owed sale once. Read once, at start.
    { "AOC_MARKETPLACE_PROCEEDS", Kind::Choice, "mail", "mail|wallet|hold", 0, 0,
      "How a marketplace seller is paid: mail = retail's sold mail (default); wallet = into the purse at the sale (non-retail stand-in); hold = owed until a mail run.",
      "trade", "[Marketplace]" },
    // features/marketplace/net/marketplace.cpp, the expiry sweep -- what becomes of a listing whose 3 days are up (docs/marketplace.md
    // "Expiry"). keep (default): it stays EXPIRED in escrow until the seller's Cancel, hidden from buyers and search -- the owner's view
    // lists it EXPIRED (SEEN, docs/marketplace-wire-browse.md:183-184, rogue f204: all 7 of the owner's listings EXPIRED) and it still
    // counts in the owner's 20 at the node; the user's rules of 2026-10-28 ("Retail: stays until cancel") and 2026-11-20 (after the
    // client round: "Stay at the market"), with 2026-11-10 ("Mail back after 7 days") between them. mail: once it has been EXPIRED for
    // AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS it comes back to its seller in a "Marketplace listing expired at <node>" mail holding the
    // escrowed item -- NON-RETAIL, no retail source, an opt-in; the texts are a labelled stand-in. An unknown value is keep, and so is
    // mail with AOC_MAIL=off. Read once.
    { "AOC_MARKETPLACE_EXPIRED", Kind::Choice, "keep", "keep|mail", 0, 0,
      "An expired marketplace listing: keep = stays in escrow, shown to its owner, until the owner cancels it (default: the user's rules of 2026-10-28 and 2026-11-20); mail = back to its seller by mail after the grace (non-retail, opt-in).",
      "trade", "[Marketplace]" },
    // The grace of AOC_MARKETPLACE_EXPIRED=mail, and only of it: how long a listing stays EXPIRED in escrow (and counts against the
    // seller's 20 at the node) before the sweep mails it back. 604800 = 7 days: the user's pick of 2026-11-10 for the default of that
    // time, kept for the opt-in, OUR CHOICE -- no retail source for the number. 0 mails at once, as the sweep did before the grace; the
    // ceiling is a year. Read once.
    { "AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS", Kind::UInt, "604800", "", 0, 31536000,
      "Seconds a marketplace listing stays EXPIRED in escrow before it is mailed back; only with AOC_MARKETPLACE_EXPIRED=mail (opt-in); 7 days by default, our choice.",
      "trade", "[Marketplace]" },
    // net/game_server/mail.inl mail_start() -> features/mail/net/mail.h -- retail's in-game mail (docs/mail.md): the town mailboxes
    // (Mailbox_C on every Village and Town Warehouse plot), the SocialComponent's export at login, the inbox, reading, claiming and the
    // 30-day expiry. off builds no service and stands no mailbox: the world is as before mail, the marketplace's proceeds `mail` run as
    // `hold` and its expired listings stay in escrow (as they do by default). Read once, at start.
    { "AOC_MAIL", Kind::Choice, "on", "on|off", 0, 0,
      "Retail's in-game mail: on = town mailboxes, the inbox and its claims; off = no mailbox stands and nothing is mailed, as before.",
      "trade", "[Mail]" },
    // net/game_server/game_server.cpp PartyFrameRelay::send_member_stats -- whether SocialComponent PlayerStatsReplication
    // deltas go out every 2 s for party members' map markers (40d32bdaa, gated on bootstrap + traffic window; #1530, #1525).
    { "AOC_PARTY_MEMBER_STATS", Kind::Choice, "on", "on|off", 0, 0,
      "Party member SocialComponent PlayerStatsReplication deltas: on = send every 2 s for far map markers and skip periodic ClientUpdateGroup resends; off = ClientUpdateGroup only.",
      "party", "[Party]" },
    // net/game_server/game_server.cpp -> features/plots/net/plot_actors.h, PlotActors' `all_lights` -- which of the buildings'
    // lights (design/node-asset-definitions.json "light", the MasterLightActor classes retail opens) stand as actors
    // (docs/plot-actors.md "Building-state actors"). all: every one, the Mayoral Hall's candles and candelabra among them, as
    // retail opens them. torch: BP_LA_KAE_Freestanding_Torch alone, one "skip light" line per other class, as before the dark
    // hall's fix (docs/open-defects.md). Read once, at start.
    { "AOC_BUILDING_LIGHTS", Kind::Choice, "all", "all|torch", 0, 0,
      "The buildings' lights: all = every MasterLightActor light retail opens (the Mayoral Hall's candles); torch = the torch alone, as before.",
      "plots", "[PlotActors]" },
    // features/marketplace/wire/marketplace_codec.h open_parameters -- whether the 200 ClientOpenMarketplaceUI carries the node's
    // tax table (INFERRED wire: the 200 was never captured). 0 sends FNodeTaxDetails at its default and charges no buyer tax, so the
    // window and the charge still agree: a fallback if the window will not open with the table.
    { "AOC_MARKETPLACE_OPEN_TAX", Kind::Bool, "1", "", 0, 0,
      "1: the marketplace window gets the node's tax table and buyers pay its MarketplaceTax; 0: no table, no tax (a fallback).",
      "trade", "[Marketplace]" },
    // net/game_server/vendors.inl handle_plot_vendor_interact / opens_vendor_store / open_vendor_store, starter_npcs.inl
    // plot_npc_placement -- the Mayoral Hall's Academic Settlement Vendor (ICD_Node_Scientific_Vendor), whose F opens retail's
    // Node_Citizen_Vendor: the settlement cloaks (Settlement Cloak I at Liege, II at Aristocrat), the enchanting recipes of the node's
    // type and the commodity certificates, for Sanctus Scrip (docs/trading.md "The Mayoral Hall's Academic Settlement Vendor"). off: he
    // stands with no IC, a 78 naming him opens nothing, and no other store open (a Citizenship Manager's 727 or dialogue, an item
    // giver) opens Node_Citizen_Vendor either (open_vendor_store), as before the store was imported. Read once.
    { "AOC_CITIZEN_VENDOR", Kind::Choice, "on", "on|off", 0, 0,
      "The Mayoral Hall's Academic Settlement Vendor: on = F opens the citizen store (settlement cloaks); off = he stands with no F, as before.",
      "trade", "[Vendor]" },
    // net/game_server/citizenship.inl citizenship() -> features/citizenship/net/citizenship_service.h account_refusal -- one town
    // per account (docs/citizenship.md section 8; the user's rule of 2026-11-01, round 14, not retail's: retail's data keeps a
    // citizenship per character and holds no account limit). on: while another character of the account is a
    // citizen of a node, the Citizenship Manager's add dialogue and the 836 refuse every other node, with a callout naming the
    // account's town; an account holding two towns from before keeps both, never a third; nothing is revoked. The shared
    // development account (AOC_AUTH=allow) is exempt: each of its characters counts as its own account. off: each character
    // its own citizenship, as before. Read once, when the citizenship rules are first used.
    { "AOC_CITIZENSHIP_PER_ACCOUNT", Kind::Choice, "on", "on|off", 0, 0,
      "One town per account: on = a character may become a citizen only of the node its account's other characters are citizens of; off = each character its own, as before.",
      "nodes", "[Citizenship]" },
    // net/game_server/elections.inl mayor_elections_start() -> features/elections/net/mayor_elections.h cast -- one mayoral ballot
    // per account (docs/mayor-elections.md section 4; the user's rule of 2026-11-01, round 14). refuse: once a character of the
    // account holds a ballot in any running election, the account's other characters are refused with a callout; the voter
    // itself may still change its ballot (retail's two callouts, W6); a ballot withdrawn (its voter renounced, moved or was
    // deleted) frees the account. replace: another character's ballot replaces the account's earlier one, retail's callout
    // "Only one mayoral ballot per account allowed" read as before (INFERRED). Read once, when the elections start.
    { "AOC_MAYOR_BALLOT_PER_ACCOUNT", Kind::Choice, "refuse", "refuse|replace", 0, 0,
      "One mayoral ballot per account: refuse = once one character of the account has voted, its other characters are refused; replace = a later character's ballot replaces the earlier one, as before.",
      "nodes", "[Elections]" },
    // features/pvp/net/game_server_pair_permissions.cpp, show_pvp_force_effect -- the PvP force flag's buff (docs/pvp-flag.md,
    // "The force flag's icon"): while a player's force flag (ServerSetPvpFlag, Alt+F) is on, the effect the client's CombatConfig
    // names for it, General_PVPForceFlag, stands on their CurrentEffects and on every open view of them, an icon with no clock.
    // Set to 1, no icon is shown; the flag itself and the pair rule are unchanged, as before the icon. An _OFF switch: a
    // Bool defaults to "0", so the icon is on as shipped. Read once, so it takes a restart.
    { "AOC_PVP_FORCE_FLAG_EFFECT_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to show no PvP force flag buff (General_PVPForceFlag) while a player's force flag is on (default: it is shown, as retail's CombatConfig names it).",
      "pvp", "[PvP]" },
    // net/game_server/game_server.cpp replicate_crate_carry -> features/pvp/data/opt_in_protection.h (docs/pvp-flag.md,
    // "Opt-in protection"): how long bRemovePVPOptInProtection stands after the last crate left the back and the crate mule
    // went away. OURS: no value is in the data; players' account of retail is "a couple minutes". Read once, at start.
    { "AOC_PVP_PROTECTION_REGRANT_SECONDS", Kind::UInt, "120", "", 0, 3600,
      "Seconds PvP opt-in protection stays removed after the last crate left the back and the crate mule went away (not in the data; players recall a couple of minutes).",
      "pvp", "[PvP]" },
    // The same function: OUR zone rule, off by default. On, a character stands without opt-in protection outside the ZOIs
    // whose bAllowPVPOptInProtection is true (the starting areas; aoc::pvp::kOptInProtectionZois). No retail reader of the
    // field was found, and a protocol observations contradicts it (docs/pvp-flag.md). Read once, at start.
    { "AOC_PVP_PROTECTION_ZONE_RULE", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to remove PvP opt-in protection outside the zones whose bAllowPVPOptInProtection is true (the starting areas); our rule, not seen in retail.",
      "pvp", "[PvP]" },
    // net/game_server/pvp.cpp, GameServer::combat_logout_linger_policy -> features/pvp/data/combat_logout_linger.h (#1907):
    // keeps a disconnecting character standing in the world when they log out or drop while Corrupted (Red PK), Combatant,
    // or in active PvP combat, so they cannot avoid death and loot drops by combat logging. Retail wiki notes a 60 s logout
    // timer while Corrupted (docs/pvp-corruption.md). Read once per process.
    { "AOC_COMBAT_LOGOUT_LINGER_OFF", Kind::Bool, "0", "", 0, 0,
      "Set to 1 to disable combat-logout lingering and despawn disconnecting players immediately even while Corrupted or in PvP combat (default: enabled).",
      "pvp", "[PvP]" },
    { "AOC_PVP_LOGOUT_LINGER_SECONDS", Kind::UInt, "30", "", 0, 300,
      "Seconds a disconnecting player stays standing in the world when in active PvP combat or Combatant-flagged (0 disables the non-corrupted timer).",
      "pvp", "[PvP]" },
    { "AOC_CORRUPTED_LOGOUT_LINGER_SECONDS", Kind::UInt, "60", "", 0, 300,
      "Seconds a disconnecting Corrupted (Red PK) player stays standing in the world (retail wiki: 60 s).",
      "pvp", "[PvP]" },
    // net/game_server/fishing.inl start_fishing() -> world/fishing/fishing_water.h -- whether Cast Fishing Pole needs water
    // near (docs/fishing.md "Where you can fish"). retail: retail's own swim volumes (design/water-volumes.json,
    // world/water_volumes.h) are asked for water within config/fishing.json water_reach_cm, its surface in a window
    // round the feet, the ground under it; with none the press is refused with "Cast hit invalid fishing location."
    // (no_water_refuses_press false: it starts and jumps to CastFail). Without the file the navmesh's water floors
    // answer along the line ahead; where neither can say the cast goes on, logged. off: a cast fishes anywhere in a
    // region's ZOI, as before the check. Read once, at the first cast or !fishing.
    { "AOC_FISHING_WATER", Kind::Choice, "retail", "retail|off", 0, 0,
      "AFK fishing's water check: retail = a press with no water within 15 m (the game's own water volumes) is refused; off = a cast fishes anywhere in a region, as before.",
      "gathering", "[Fishing]" },
    // net/game_server/game_server.cpp, GameServer::design_catalogs -> items/set_bonus_catalog.h `TierRule`: which rarity a
    // gear set's threshold of k pieces reads. retail: the k-th highest among the set's worn pieces, the client's own rule
    // for the set's stats and effects (protocol-ref, protocol-ref) and what retail's server held (6 Rare + 2 Uncommon heavy
    // pieces: ArmorType_Heavy_3). lowest: the lowest worn piece for every threshold, as before. Read once, when the design
    // catalogs load.
    { "AOC_SET_BONUS_TIER", Kind::Choice, "retail", "retail|lowest", 0, 0,
      "A gear set's tier: retail = a k-piece bonus reads the k-th best worn piece's rarity; lowest = the lowest worn piece, as before.",
      "items", "[SetBonus]" },
    // net/game_server/buy_orders.inl buy_order_node_biome -> features/nodes/net/buy_orders.h -- which recipes a node's buy orders
    // offer (docs/buy-orders.md "Biomes"). biome: a recipe's AvailabilityPredicate read at the node's GetNodeBiome(), its ZOIRecord's
    // Biome (design/zois.json), so an Anvils node is offered the Commodity_ANV_* recipes and their Anvils materials (Discord R15-7);
    // only the Riverlands result is captured (Winstead, Joeva). riverlands: every node is offered the Riverlands recipes, as before.
    // Read once.
    { "AOC_BUY_ORDER_RECIPES", Kind::Choice, "biome", "biome|riverlands", 0, 0,
      "Buy-order recipes: biome = each node is offered its own biome's (the Anvils' at Vhalgadim); riverlands = every node the Riverlands ones, as before.",
      "nodes", "[BuyOrders]" },
    // net/game_server/buy_orders.inl buy_orders_start -> features/nodes/net/buy_orders.h BuyOrders::set_reserve -- what scheduling a buy
    // order does to the node's treasury (docs/buy-orders.md "Money", round 18 bugs 4 and 14). take: the order's cost (the panel's "Total
    // Reserve Required") leaves the treasury in the transaction that stores the order, and the share the undelivered units stand for
    // returns when the order is swept (INFERRED: the players' report and ECoffersChangedReason::ExpenseBuyOrder). gate: the treasury
    // must hold the cost and nothing is taken -- the ten captured retail schedulings, whose 256 never fell -- as before. Read once.
    { "AOC_BUY_ORDER_RESERVE", Kind::Choice, "take", "take|gate", 0, 0,
      "Buy-order reserve: take = a scheduled order's cost leaves the node's treasury and its unspent share returns at the end; gate = the treasury must hold it, nothing is taken, as before.",
      "nodes", "[BuyOrders]" },
    // net/game_server/game_server.cpp, GameServer::respawn_departing_dead -> net/emberspring_service.cpp,
    // EmberspringService::respawn_on_departure -- a character that leaves the world dead (a disconnect, a relog, a
    // client restart, a kick, the server stopping) is stored at the respawn point the server's own Respawn would have
    // sent it to: the shrine a respawn on its way chose, else the nearest Emberspring it is attuned to, else its home.
    // So its next login, which builds it alive, gets it up there and not where it fell (R15-4). The same point is
    // stored at the death's first settle pass too (EmberspringService::hold_dead_respawn), for a server killed while
    // it lies dead -- the native start script's Stop-Process, a crash -- which runs no departure and no stop. What retail does
    // with a dead logout is not captured (INFERRED from its window's own default, docs/moving-a-player.md "A character
    // that leaves the world dead"). Set to 1, neither is done: the stored position stays the corpse's last grounded
    // move, as before. An _OFF switch: a Bool defaults to "0", so what is on as shipped is named by its off state.
    // Read once per process.
    { "AOC_DEAD_DEPARTURE_RESPAWN_OFF", Kind::Bool, "0", "", 0, 0,
      "1 lets a character that leaves the world dead, or lies dead when the server is killed, log back in where it fell, alive (default: it comes back at the Emberspring its respawn would have taken it to).",
      "abilities", "[Respawn]" },

    // game_server_inventory.cpp, GameServer::settle_mount_effects, and boats.inl, settle_boats -- a mount nobody rides,
    // and an unridden Rowboat, is put away once its owner is 100 m from it (ABaseCharacter::MountDesummonDistanceCentimeters,
    // switched on by retail's mount base Blueprints and BP_RowBoatBase; docs/mounts.md "Left behind"). When it is checked is INFERRED. An _OFF switch: on as shipped. Read each heartbeat (cached).
    { "AOC_MOUNT_DISTANCE_DESUMMON_OFF", Kind::Bool, "0", "", 0, 0,
      "1 leaves a summoned mount, or an unridden Rowboat, standing however far its owner goes (default: put away once the owner is 100 m from it, as retail's).",
      "net", "[Mount]" },

    // game_server.cpp, GameServer::start() -- SO_RCVBUF of the game socket, in KB. The kernel default (rmem_default,
    // 208 KB live) held ~100 ms of traffic and overflowed while the receive thread waited for client_mu_ (2026-11-01).
    // The kernel caps the request at net.core.rmem_max and doubles it for its own bookkeeping.
    { "AOC_UDP_RECEIVE_BUFFER_KB", Kind::UInt, "1024", "", 64, 65536,
      "SO_RCVBUF of the game's UDP socket in KB (the kernel caps it at net.core.rmem_max); read at start.",
      "net", "[GameServer]" },

    // net/design_library.cpp, DesignLibrary::freehold_estates -- retail removed freeholds in 0.15.0 before the
    // Harbinger corrupted areas (HarbingerEvent_JUN|SAN|TUR_Harb) were added to Verra_World_Master, leaving 6 legacy
    // painted estates overlapping those corrupted zones (#1888). By default (0), their server-generated
    // placements are cleared at load so no well/house spawns in corrupted ground and none can be purchased; set 1 to
    // keep all 234 placements.
    { "AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF", Kind::Bool, "0", "", 0, 0,
      "1 keeps freehold well/house placements overlapping Harbinger corrupted zones (default: suppressed so no freehold appears in corrupted areas).",
      "freeholds", "[Freeholds]" },

    // net/game_server/monster_population.cpp, load_monster_population -- clearance margin in cm around each buildable
    // freehold estate's fence footprint (FreeholdLayout::fence_bounds) within which ordinary world.json wilderness mob
    // spawns are excluded at load so spiders/bears do not spawn inside freehold houses or yards (#1908; e.g.
    // Miraleth_S_4). 0 disables exclusion and leaves retail wilderness spawns untouched. Read once when population loads.
    { "AOC_FREEHOLD_MOB_EXCLUSION_CM", Kind::UInt, "2000", "", 0, 10000,
      "Clearance margin in cm around claimed buildable freehold fences holding ordinary world.json mob spawns out of the world (0 = off, default 2000 = 20 m).",
      "freeholds", "[Population]" },

    // features/shop: master feature gate for the cosmetics-only shop (arise_shop edge service and game server wardrobe/mail delivery).
    { "AOC_SHOP_ENABLED", Kind::Bool, "0", "", 0, 0,
      "1 enables the optional shop module integration when linked (default: 0, disabled).",
      "shop", "[Shop]" },

    // net/game_server/world_props.cpp, GameServer::initialize_world_props -- static plain-Actor world props
    // (camp tents, crates, watchtowers; design/world-props.json, #1497/#81). Set 0 to disable.
    { "AOC_WORLD_PROPS", Kind::Bool, "1", "", 0, 0,
      "1 loads and replicates static plain-Actor world props from design/world-props.json (camp tents, crates, watchtowers); 0 disables them.",
      "population", "[WorldProps]" },
};
// clang-format on

std::span<const Entry> entries() { return kEntries; }

namespace detail {

int find_index(std::string_view name) {
    for (size_t i = 0; i < std::size(kEntries); ++i)
        if (kEntries[i].name == name) return static_cast<int>(i);
    return -1;
}

bool choice_matches(std::string_view choices, std::string_view value) {
    size_t start = 0;
    while (true) {
        const size_t sep = choices.find('|', start);
        const std::string_view token =
            choices.substr(start, sep == std::string_view::npos ? std::string_view::npos : sep - start);
        if (token == value) return true;
        if (sep == std::string_view::npos) return false;
        start = sep + 1;
    }
}

std::string resolve(const Entry& entry, const char* env) {
    switch (entry.kind) {
    case Kind::Bool:
        // Unset: the entry's default (every Bool was "0" until AOC_TESTING_VENDORS, which is on until the launch).
        if (!env) return std::string(entry.default_value);
        return env[0] == '1' ? "1" : "0";

    case Kind::String:
        return env ? std::string(env) : std::string(entry.default_value);

    case Kind::UInt: {
        if (!env || !env[0]) return std::string(entry.default_value);
        // strtol/long is 32 bits on MSVC, so a legitimate max_value of
        // 0xFFFFFFFF parsed and compared as `long` wraps to -1 and every
        // range check fails. Parse and compare in uint64_t instead.
        // strtoull() silently accepts a leading '-' by wrapping the negative
        // value, so reject it explicitly before parsing.
        if (env[0] == '-') {
            spdlog::warn("{} {}='{}' is not a valid number -- using the default ({})",
                         entry.log_tag, entry.name, env, entry.default_value);
            return std::string(entry.default_value);
        }
        char* end = nullptr;
        errno = 0;
        const uint64_t value = std::strtoull(env, &end, 10);
        const uint64_t default_value =
            std::strtoull(std::string(entry.default_value).c_str(), nullptr, 10);
        if (end != env && *end == '\0' && errno == 0
            // The default is always accepted, even outside [min_value,
            // max_value]: AOC_GATHERING_FORCE_QUALITY's 0 = off sits below
            // its own 1..1000 range on purpose.
            && (value == default_value
                || (value >= static_cast<uint64_t>(entry.min_value)
                    && value <= static_cast<uint64_t>(entry.max_value))))
            return std::to_string(value);
        spdlog::warn("{} {}='{}' is not a valid number -- using the default ({})",
                     entry.log_tag, entry.name, env, entry.default_value);
        return std::string(entry.default_value);
    }

    case Kind::Choice: {
        if (!env || !env[0]) return std::string(entry.default_value);
        std::string lowered(env);
        for (char& c : lowered) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (choice_matches(entry.choices, lowered)) return lowered;
        spdlog::warn("{} {}='{}' is not {} -- using the default ({})",
                     entry.log_tag, entry.name, env, entry.choices, entry.default_value);
        return std::string(entry.default_value);
    }
    }
    return std::string(entry.default_value);
}

}  // namespace detail

const std::string& resolved(std::string_view name) {
    const int idx = detail::find_index(name);
    if (idx < 0) throw std::invalid_argument("dev_settings: unknown switch '" + std::string(name) + "'");
    static std::once_flag once[std::size(kEntries)];
    static std::string cache[std::size(kEntries)];
    std::call_once(once[idx], [idx] {
        const Entry& entry = kEntries[idx];
        cache[idx] = detail::resolve(entry, std::getenv(entry.name.data()));
    });
    return cache[idx];
}

std::vector<Effective> all() {
    std::vector<Effective> result;
    result.reserve(std::size(kEntries));
    for (const Entry& entry : kEntries) result.push_back({entry, resolved(entry.name)});
    return result;
}

}  // namespace aoc::config::dev_settings
