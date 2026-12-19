// Included inside GameServer (game_server.h), after quest_objects.inl. A file split, not a class split.
//
// AFK fishing, Economy_FishingCast (docs/fishing.md): the player presses Cast Fishing Pole with a rod in slot 35
// and the server runs the rest by itself, as retail's did in three captures (46 cycles, 16 fish):
//
//   * the press: an ordinary ServerTriggerAbility. `run_admitted_trigger` runs its gates (cooldown, may_use's
//     rod check through `fishing_requirement`, the cost) and hands the use here (`start_fishing`) instead of
//     `confirm_ability`. The confirmation is retail's: CastDuration 0, predicted 1, the fishing montage from 0;
//     the 1 s cooldown with it; Fishing_Buff on with no clock.
//   * the loop (`tick_fishing`, every combat tick): after the gathering duration plus the 1-in-100 wait the item
//     jumps to LoopEnd (the bite); 4.35 s later the cycle settles -- the rod loses 1 (302
//     ClientUpdateItemDurability), the region's tier table is rolled through develop's gathering grant (the fish
//     into the bags with the "Acquired" toast, Fishing and Adventuring XP), the node-XP line on a catch, the
//     "Not even a nibble..." line on an empty cast (INFERRED, a switch).
//   * the end: moving, combat, death, the rod off or broken, a second press, the client's ServerEndAbility --
//     the item jumps to AbilityEnd, the buff comes off, and 1.97 s later the item goes out again with no
//     montage (`end_ability` through ServerCasts). No ClientEndAbility, as retail.
//
// Where: the ZOI the player stands in (the area map creature loot already reads) names the region, and the
// region's Lakes interaction is fished -- INFERRED (docs/fishing.md "Where"). Water near: a press with no water within
// config/fishing.json water_reach_cm is refused (or, with no_water_refuses_press off, jumps to CastFail); retail's own
// water volumes (design/water-volumes.json) answer first, the navmesh's water floors second
// (world/fishing/fishing_water.h, AOC_FISHING_WATER).
// Every switch is config/fishing.json's (world/fishing/fishing_settings.h); every step logs "[Fishing] ...".

// ---- Data and switches ---------------------------------------------------------------------------------------

struct FishingRun {
    aoc::world::fishing::Session session;
    aoc::world::GatheringNode node;                  // Gathering::start_interaction's, named after the water
    uint32_t item_id = 0;                            // the use's ReplicatedActiveAbilities item (and instance)
    std::optional<int32_t> client_instance_id;       // trigger's ClientInstanceId for ClientEndAbility on cancel (#2014)
    aoc::protocol::emit::ActiveAbility last;         // the item as last sent
    std::chrono::steady_clock::time_point pressed_at{};
    std::chrono::steady_clock::time_point rod_checked_at{};
    bool rod_worn = true;
    float rod_durability = 1.0f;
    bool rod_read_failed = false;
    // A cast with no water ahead (AOC_FISHING_WATER): when its lure is down and it jumps to CastFail.
    std::optional<double> cast_fails_at;
};
std::map<std::string, FishingRun> fishing_runs_;     // by client key
// Ended AFK fishing item IDs left in ReplicatedActiveAbilities by ServerCasts::ended, deleted on next cast (#2014).
std::map<std::string, std::pair<uint64_t, uint32_t>> stale_fishing_items_;
std::mt19937 fishing_rng_{static_cast<uint32_t>(aoc::util::random_seed64())};
std::optional<aoc::world::fishing::FishingCatalog> fishing_catalog_;
bool fishing_catalog_tried_ = false;
std::optional<aoc::world::fishing::FishingSettings> fishing_settings_;
std::optional<std::filesystem::file_time_type> fishing_settings_written_;
std::optional<aoc::world::WaterVolumes> water_volumes_;
bool water_volumes_tried_ = false;
std::chrono::steady_clock::time_point fishing_settings_checked_{};
bool fishing_tree_missing_said_ = false;

/// design/fishing.json, read once (design generator). Missing: every cast is refused.
const aoc::world::fishing::FishingCatalog* fishing_catalog();

/// design/water-volumes.json, read once (tools/pak --water; world/water_volumes.h): retail's swim, sea and anti volumes,
/// what a cast's water is asked of first. Missing or not understood, said once, and the navmesh answers instead.
const aoc::world::WaterVolumes* water_volumes();

/// config/fishing.json, read again whenever it changes (looked at once in two seconds, as story_settings()).
const aoc::world::fishing::FishingSettings& fishing_settings();

/// How far `!fishing` looks for the nearest water when none is within the cast's reach.
static constexpr double kFishingWaterLookCm = 10000.0;

/// AOC_FISHING_WATER (config/dev_settings.h): whether a cast needs water near. Read once, at
/// the first cast or !fishing (the only callers), never at server start.
static bool fishing_water_check();

/// The water a cast from where the player stands finds within config/fishing.json water_reach_cm
/// (world/fishing/fishing_water.h). First retail's own volumes (design/water-volumes.json): the nearest water any way the
/// player faces, its surface within water_below_feet_cm under the feet and water_above_feet_cm over them, the ground
/// under it (the landscape, a node town's own landscape: world/water_ground.h). Without them the navmesh's water floors
/// on the line ahead (the player's facing), as far above or below as the reach. Unknown with no position, or neither
/// to ask.
aoc::world::fishing::WaterProbe fishing_water_near(const ClientState& cs, std::optional<double> reach_cm = std::nullopt);

/// Why neither could answer, for the log and `!fishing`.
std::string fishing_water_unknown_why();

/// What a probe found, for the cast's log line and `!fishing`: the distance, the surface against the feet, the
/// water's own interaction (FishingDataId, design/fishing.json) and who answered.
std::string fishing_water_found(const aoc::world::fishing::WaterProbe& probe, double feet_z);

/// Which test refused the water `fishing_water_near` just found none of (world/water_volumes.h `WaterMiss`): ": ..." for a
/// refusal's log line and `!fishing`, so "no water" says whether there was no box, or a box the window or the ground
/// turned away. Asked apart from the probe, so only a refusal pays for it; nothing when the navmesh answered.
std::string fishing_water_missed(const ClientState& cs);

/// Whether an AFK fishing session holds this connection's Cast Fishing Pole use (run_admitted_trigger,
/// ServerEndAbility and expire_active_ability leave such a use alone; it ends itself).
bool fishing_owns_use(const std::string& client_key) const;

/// The Fishing level of a character, for the log and the Fishing tree.
uint32_t fishing_level(const aoc::world::CharacterSnapshot& state);

// ---- The cast is known: the Fishing skill tree ---------------------------------------------------------------

/// The Fishing tree's automatic ranks -- Fishing_FishingPole (Cast Fishing Pole, level 1), Fishing_SurveyPylon
/// and Economy_SportFishingCast (level 0) -- for every character, on its Fishing level. Retail carries the cast's
/// id in 60 captures outside any fishing pack, so every character knows it (INFERRED, `grant_fishing_tree`);
/// without it `handle_ability_trigger` drops the press as "names no ability this character knows". Called from
/// `reconcile_automatic_skills`, which stores, sends and takes back these ranks like the class tree's.
void add_fishing_tree_ranks(const aoc::world::CharacterSnapshot& state,
                            std::vector<aoc::abilities::SkillGrant>& reachable,
                            std::vector<aoc::abilities::SkillGrant>& every);

// ---- The press -------------------------------------------------------------------------------------------------

/// may_use's answer for Economy_FishingCast's `HasValidEquipment(GetInstigator(), EEquipSlot::FishingRod)`, which
/// the effect engine has no function for: a rod in slot 35 that is not broken (an item with no creation state
/// has no durability to break). nullopt for every other ability.
std::optional<bool> fishing_requirement(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                        const aoc::abilities::AbilityDefinition& definition);

/// A press of Cast Fishing Pole that passed every gate of `run_admitted_trigger`: start a session, or end the
/// one running (a second press). Called instead of `confirm_ability`.
void start_fishing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, const aoc::protocol::emit::AbilityTrigger& trigger);

/// The use's confirmation (captured_fishing_confirm_tank_pkt93): a new item, predicted 1, CastDuration 0, the
/// fishing montage from its start. False when it could not go out.
bool confirm_fishing_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run);

/// The item jumped to a montage section (LoopEnd, AbilityEnd, CastFail): retail's server-driven update,
/// predicted 0, may jump, counter + 1.
bool send_fishing_item(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run,
                       float position, const char* section);

/// A montage section's time from design/fishing.json, or the build's own copy when the file is not there.
float fishing_section(std::string_view section);

// ---- The loop --------------------------------------------------------------------------------------------------

/// Every combat tick: each session's end conditions, its bite, its result and its end item, on its own clock.
void tick_fishing();

/// A cast with no water ahead (AOC_FISHING_WATER): its lure is down in no water, so (INFERRED) the gathering fails --
/// retail's Economy_Fishing_Cast_Fail, HasAbilityGatheringFailed -> CastFail -- and the session ends there, with
/// the no-water line (config/fishing.json no_water_callout, INFERRED).
void fail_dry_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run);

/// The bite: the item jumps to LoopEnd (retail's reel-in) and the cycle settles a reel later.
void fishing_loop_complete(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run);

/// A rod's DurabilityLossFormula (Artisan_Fishing_Pole_DurabilityLoss, "1") through the character's own sheet,
/// by the evaluator a gathering tool's formula goes through (world::evaluate_tool_wear, no GetItemMaxDurability()
/// answer: a rod's formula asks nothing); 1 when it cannot be.
double fishing_durability_loss(const aoc::world::CharacterSnapshot& state, uint64_t interaction_id);

/// The rod worn down by one cycle: stored, replicated to the character and told to the client (302
/// ClientUpdateItemDurability, captured_fishing_durability_302_*). Returns the durability now; unchanged when
/// nothing wore it (the switch, or a rod with no creation state).
float wear_fishing_rod(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       FishingRun& run);

/// The empty cast's line (INFERRED: retail sends nothing; config/fishing.json empty_catch_callout) and a dry cast's
/// (no_water_callout): a General callout, type 1, chat 2, as the bag-full line's shape
/// (captured_callout_inventory_full_pkt904).
bool send_fishing_callout(ClientState& cs, const std::string& client_key, const std::string& text);

/// A cycle's result: the rod, the roll and the grant, the lines, then the next cycle -- or the end, for a
/// broken rod or a grant that could not run.
void fishing_result(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, FishingRun& run,
                    const aoc::world::CharacterSnapshot& state);

// ---- The end ---------------------------------------------------------------------------------------------------

/// The session ends (captured_fishing_abilityend_tank_pkt36682, _buff_remove_tank_pkt36687): the item jumps to
/// `section` (AbilityEnd; CastFail for a grant that could not run), Fishing_Buff comes off, and the item goes out
/// once more with no montage `end_item_delay_seconds` later (`finish_fishing_end`).
void end_fishing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& reason,
                 const std::string& section = "AbilityEnd");

/// The end item: the use's item again with no montage (net/server_cast.h, captured_fishing_end_null_tank_pkt36797),
/// out of the active abilities, and the session over. No ClientEndAbility: retail sent none.
void finish_fishing_end(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// ---- GM commands (docs/chat-commands.md, docs/fishing.md "Live check") -----------------------------------------

/// `!fishing [spots | kit [tier]]`: what a cast of Cast Fishing Pole would fish where you stand (the ZOI, its
/// region, the interaction, the tier table your certification and rod make pay, and what is in it), your rod, your
/// Fishing level and the session if one runs; retail's own places to fish from, each with its `!goto`; and, in one
/// go, the plain rod of a tier, the Flying Lure and five Saltwater Chum with their "Acquired" toasts.
void add_fishing_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
