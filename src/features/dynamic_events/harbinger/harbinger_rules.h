#pragma once

// The Harbinger's own rules on this server (Harbinger milestone H0, the owner's decisions of 2026-11-13): it runs by a
// GM's start only, in one region the GM names, with its core alone.
//
//  * Core only. The Master's root (GBL_EVT_HAR_Master, 62 objectives) runs its 10 core objectives -- the warning, the
//    four phase SubQuests P0-P3, Victory, the Void Gate's two, the P0-P3 gate and the lockout -- and the stage quests
//    they start. Its other 52 root objectives (the corruption spread: the tick, the tendrils, the A1-C4 sieges and
//    their forward bases) are never activated, succeeded, failed, reset or jumped to (`left_out`); retail's own lists
//    that name one do nothing here. An approximation, said once a run.
//  * Held chests. The three P3 lobby chests are optional Interact objectives no server path opens: held, as a DefendNPC
//    tracker with nothing to track is (rule 2.3.9), so the Master starts (`held_interact`). Since H8a their chests stand
//    (below); the objectives stay held until H8b builds the 60 s channel.
//  * Regions. A GM names the region the Master runs in: jun|jundark, san|sandsquall, tur|turquoise, or the slot's
//    number (1 JUN, 2 SAN, 3 TUR, the slots' order in the data); each is the slot whose place is that region's
//    Harbinger place (HarbingerEvent_<JUN|SAN|TUR>_Harb, PROVEN from the slots' data).
//  * Phases. `!worldevent stage harbinger p0|p1|p2|p3|victory` succeeds the phase the run is in, then the next, in
//    turn (InitialWarning -> P0 -> P1 -> P2 -> P3 -> Victory), and never goes back.
//  * Region filters (H0b). Every slot's P2 places all four commander entries (the region's three and a test Pall) and
//    its P3 every region's lobby sets with the test ones; their population filters (t124: EVT_GBL_HARB_Core_JUN | SAN |
//    TUR | TestLevel, read by WorldEventSets and the spawn book) leave each run its own region's commander and lobbies
//    (JUN 89, SAN 87, TUR 91 lobby entries) and never the test ones. H0's force for P2 and P3 is gone with it. One of
//    TUR's 91 has a world position for its offset (`kTurStraySet`, the plan's D14); since H7a it stands there, in
//    Lobby B.
//  * goto. 10 m beside the region's Void Gate socket (the HarbingerVoidGate parent socket the Void Gate's set stands
//    at), at the landscape there + 150 cm.
//  * The Exterior (H1, DESIGN.md D15). Each region's t361 group `<REG>_Harbinger_Exterior` (JUN 63 placements / 163
//    entries, SAN 33 / 86, TUR 74 / 194; EventExterior) stands at the run's start through its spawn book, owned by
//    (the root, the group's id), so it stands through every phase and goes at the run's end (the owner's Q1: only
//    during a run); exterior_always_on stands all three from the first tick instead, once, and a run counts their
//    kills. JUN's one BP_Ancients_CorruptedEssenceStore_C (a prop, L1, no Blueprint) is skipped. The operator's
//    harbinger_exterior thins it (`half`: every second placement), retires it once the run is past P0 (`p0`) or
//    stands none (`off`).
//  * P0's bar (H1). P0_Kill (Kill 5, each success +1 `assault`, then armed again) counts by its tag query ALL(character):
//    every Ancient of the Master's sets holds character.ancient (its pool, written by make_world_events.py; the
//    Exterior's 442 creature entries among them), and P0_Bar succeeds at `assault` >= 100 within 18000 s: 500 kills by
//    participants (a death a participant killed or hurt, EventRuntime::note_death). Retail's own area rule (which
//    deaths count) is UNKNOWN.
//  * P1's waves (H4). Timer1 300 s, Wave1 (kill 50 of 55), Timer2 120 s, Wave2 (35 of 37), Timer3 120 s, Wave3 (the 7
//    Ancient Lords of 19), each wave 3600 s, Refill 600 s (`waves`): plain world-quest data. Each stands at its core's
//    Pop socket; Jundark's is mis-tagged and taken by its name (the plan's D13, an approximation said once a run). A
//    wave's leftovers go as it ends (`leftover_sets`: its spawns' DespawningStrategy Immediate with
//    bCleanupActionsOnComplete, INFERRED).
//  * P2's commander (H5a). P2_Timer 120 s, then P2_Slay: kill the region's one Ancient Commander (the entry its filter
//    admits, H0b) within 7200 s. It stands at its slot's Commander socket, level 28, NoRespawn, and its corpse rolls its
//    population asset's Corrupted_Ancient_Commander_<Name>_WorldBoss (`commanders`). Its kill succeeds P2, whose
//    on_success activates VoidGate_Explode and P3; the timeout fails P2, whose on_failure activates VoidGate_Explode and
//    Victory (plain world-quest data). A death no participant killed or hurt counts for nothing, and NoRespawn never
//    stands it again, so P2 then waits out its timer (as a GM's despawn of it does).
//  * P3's lobbies (H7a). P3_Spawns stands the region's three lobbies (`lobbies`: JUN 25/27/37, SAN 22/28/37, TUR
//    26/28/37 entries), level 28, Refill 300 s (the Lords 1800, the Hoarders 600); each named rare is a 1-in-4 class
//    choice by weight, and the Lords' is their only one. NamedKill A-C stay dormant, as retail. P3_LootTimer 10800 s,
//    then P3_Evacuate 120 s, completes P3; P3_Spawns ends with it, so the lobbies go then (H4's leftover rule) and at a
//    stop. TUR Lobby B's entry 5 stands at its offset read as a world position (the plan's D14).
//  * P3's Blood Hoard chests (H8a). The three Chest objectives (A, B, C: Interact, awake, hidden, optional) start with P3
//    and their on_start stands each one's set, EVT_GBL_HARB_Core_BloodHoard_Chest<X> (one entry, NoRespawn,
//    ExactLocation), at the region's Chest<X> socket (`chests`). The entry stands as an object, as M3's reward chest
//    (EventSetEntry::blood_hoard), with its own ICD and PID; the class the server opens it as is the operator's
//    harbinger_chests (`ChestMode`). Each draws one plain circle on the map though its objective is hidden
//    (harbinger_chest_markers). A press is refused: the 60 s channel, Blood Mark and the rewards are H8b. They go as P3
//    ends (each Chest objective's despawn Immediate, H4's leftover rule) and at a stop.
//
// Pure: the catalog's types and a ground function; no server type.

#include "features/dynamic_events/data/event_types.h"
#include "features/dynamic_events/data/world_event_catalog.h"
#include "features/dynamic_events/data/world_event_sets.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::dynamic_events {
class WorldQuestRun;
}

namespace aoc::dynamic_events::harbinger {

/// Loads all Harbinger rule tables (core objectives, regions, phases, waves, commanders, lobbies, chests) from
/// `design/harbinger-rules.json`. Called once at server startup from --design-dir; unit tests also auto-resolve
/// `design/harbinger-rules.json` relative to the working/executable directory on first access.
void load_rules(const std::filesystem::path& path);

/// The Master's quest name, and the word that names it in a GM's command (named() finds six Harbinger events in it).
inline constexpr std::string_view kMaster = "GBL_EVT_HAR_Master";
inline constexpr std::string_view kWord = "harbinger";

/// One of the Master root's 10 core objectives: its 1-based number in the root (`!worldevent stage <event> <n>`), id
/// and name.
struct CoreObjective {
    int stage = 0;
    uint64_t id = 0;
    std::string name;
};
const std::array<CoreObjective, 10>& core_objectives();
bool core_objective(uint64_t objective);

/// The Master: the event of kind harbinger_master (make_world_events.py kind_of).
bool is_master(const WorldEvent& event);
/// `harbinger`, any case: the Master.
bool names_master(std::string_view words);

/// The quests of the Master's tree its core can start: the root, and the stages a core SubQuest objective starts
/// (P0-P3), and theirs. Every quest of any other event's tree.
std::set<uint64_t> core_quests(const WorldEvent& event);
/// A root objective of the Master that is not core: never activated here.
bool left_out(const WorldEvent& event, uint64_t quest, uint64_t objective);
/// Whether the objective runs here: in a core quest and not left out (every objective of any other event).
bool runs(const WorldEvent& event, uint64_t quest, uint64_t objective);
/// An optional Interact objective of a core quest of the Master (the three P3 lobby chests): held.
bool held_interact(const WorldEvent& event, uint64_t quest, const WorldObjective& objective);

/// A region the Master runs in.
struct Region {
    std::string code;    // JUN, SAN, TUR: the slots' "Harbinger Event <code>"
    std::string word;    // jun, san, tur
    std::string long_word;  // jundark, sandsquall, turquoise
    std::string name;    // Jundark, Sandsquall Desert, Turquoise Sea: the slot's level zone's display name
    uint64_t location = 0;    // the slot's place, HarbingerEvent_<code>_Harb (t286)
    uint64_t gate_socket = 0; // the Void Gate's HarbingerVoidGate socket (world-event-sets.json)
    Vec3 gate;                // that socket's point
    double goto_bearing_deg = 0;  // where goto lands from the gate: x += 10 m cos, y += 10 m sin
};
const std::array<Region, 3>& regions();
/// jun|jundark, san|sandsquall, tur|turquoise (any case); nothing for any other word.
const Region* region_of_word(std::string_view word);
/// The region whose place is `location`; nothing for any other.
const Region* region_of_location(uint64_t location);
/// "jun (Jundark), san (Sandsquall Desert) or tur (Turquoise Sea)".
std::string region_choices();
/// The event's slot whose place is the region's; nothing when it has none. Its 1-based number in `place`.
const WorldSlot* region_slot(const WorldEventCatalog& catalog, const WorldEvent& event, const Region& region,
                             int* place = nullptr);

/// The Master's phases, in the order a run goes through them.
enum class Phase { Warning, P0, P1, P2, P3, Victory };
/// p0, p1, p2, p3, victory (any case); not the warning, which is where every run starts.
std::optional<Phase> phase_of_word(std::string_view word);
std::string_view phase_word(Phase phase);
/// The root objective of the phase: InitialWarning (35), CORE_P0 (56), CORE_P1 (57), CORE_P2 (36), CORE_P3 (58),
/// Victory (38).
uint64_t phase_objective(Phase phase);
/// The phase the run is in: the latest phase objective counting in the root, else (none counting) the latest that
/// has started or ended; nothing before the root starts. A raw stage jump back stops the later phase objectives
/// and leaves them `started`, so the counting one goes first.
std::optional<Phase> phase_now(const WorldQuestRun& run);

/// The one P3 lobby entry whose data offset is a world position (the plan's D14): TUR Lobby B's entry 5
/// (TUR_Harbinger_Lobby_B_CR_Avg_2BroodTryant_1Soulmaw_2Melee, t234 0x5429e8d56bf100ef, Ancient_FootSoldier_C,
/// SnapToGround). Its offset (-1465983.5, 418378.1, 10077.1) added to its placement's point lands at about (-2929962,
/// 834909, 18882), 15.4 km from TUR's Void Gate and outside Seahook; read as a world position it is 25.8 m from TUR's
/// Lobby B socket and 2.3 m across from its Chest B socket. Since H7a make_world_events.py places it there (the placed
/// entry's `approximation` harbinger_absolute_offset, `kAbsoluteOffsetApproximation`: INFERRED, the spot its designer
/// meant; what retail does with it is UNKNOWN), said once a run as it stands. By x and y it is by Chest B, but its point
/// is 18.1 m over the Lobby B socket and the first floor under it is SM_RitualPit_Pillar's top, so it stands about
/// 10.5 m up, 11 m over the other four of its set on Lobby B's floor (test_world_event_ground, measured 2026-11-14;
/// whether players can reach it there, the TUR teleporters being left out, is UNKNOWN).
inline constexpr uint64_t kTurStraySet = 0x5429e8d56bf100efULL;
inline constexpr uint32_t kTurStrayKey = 5;

/// Where goto lands: 10 m from the region's gate on its bearing, at `ground` there + 150 cm (the gate's height + 150
/// where `ground` knows nothing).
Vec3 goto_point(const Region& region, const std::function<std::optional<double>(double x, double y)>& ground);
inline constexpr double kGotoBesideCm = 1000;
inline constexpr double kGotoOverGroundCm = 150;

// ---- H1: P0 and the Exterior -------------------------------------------------------------------------------------------

/// P0's quest (GBL_EVT_HAR_MSTR_CORE_P0, started by CORE_P0 56), its kill objective (P0_Kill: Kill 5, its on_success
/// +1 `assault`, ResetObjective and ActivateObjective of itself) and its bar (P0_Bar: Custom, the quest's `assault`
/// >= 100, Timeout 18000 s). PROVEN: design/world-events.json.
inline constexpr uint64_t kP0Quest = 0x5429e918d8650004ULL;
inline constexpr uint64_t kP0Kill = 0x5429e918db160005ULL;
inline constexpr uint64_t kP0Bar = 0x5429e91e2f210011ULL;
inline constexpr std::string_view kAssault = "assault";

/// config/world-events.json `harbinger_exterior`.
enum class ExteriorMode { All, Half, P0, Off };
/// all, half, p0, off (any case); nothing for any other word.
std::optional<ExteriorMode> exterior_mode(std::string_view word);
std::string_view exterior_mode_word(ExteriorMode mode);
/// Whether a run's own Exterior stands in `phase` (nothing: not started): all and half always, p0 until the run is
/// past P0 (the warning and P0), off never.
bool exterior_wanted(ExteriorMode mode, std::optional<Phase> phase);

/// Whether an entry can stand on this server: a class of it has a Blueprint (JUN's CorruptedEssenceStore has none).
bool entry_stands(const EventSetEntry& entry);
/// What of a region's Exterior stands under `mode`: every placement (all, p0), every second one (half: the 1st, 3rd,
/// ...) or none (off), each with the entries that cannot stand (entry_stands) taken out and their class names added to
/// `skipped`; a placement left with no entry is left out. Each placement's location is set to `place` (the run's slot
/// place; 0 for the all-day Exterior).
std::vector<EventSetPlacement> exterior_placements(const EventExterior& exterior, const WorldEventSets& sets,
                                                   ExteriorMode mode, uint64_t place,
                                                   std::vector<std::string>* skipped = nullptr);
/// The Exterior's sets (each placement's).
std::set<uint64_t> exterior_sets(const EventExterior& exterior);
/// The placed entries whose point lies outside `box` in x and y (JUN 1, SAN 0, TUR 7 of the region's own place: a
/// player who stands there is not in the run).
size_t entries_outside(const EventExterior& exterior, const WorldBox& box);

// ---- H4: P1's three waves ----------------------------------------------------------------------------------------------

/// P1's quest (GBL_EVT_HAR_MSTR_CORE_P1, started by CORE_P1 57). PROVEN: design/world-events.json.
inline constexpr uint64_t kP1Quest = 0x5429e918d79d0003ULL;

/// One of P1's three steps: its countdown (Custom, succeeds on its timer and activates the wave), its wave (Kill, fails
/// on its timer) and the set the wave's on_start stands at the spawn parent VoidGate. PROVEN (design/world-events.json,
/// world-event-sets.json): Timer1 300 s -> Wave1 kills 50 of EVT_GBL_HARB_Core_Wave1 (55 entries, pool by its set);
/// Timer2 120 s -> Wave2 35 of EVT_GBL_HARB_Core_Wave2 (37, by its set); Timer3 120 s -> Wave3 7 of
/// EVT_GBL_HARB_Core_Wave_Lord (t230 0x5429e91bed7c0022: the 7 Ancient_Lord_C L27 of EVT_GBL_HARB_Core_Wave3's 19, by
/// instance); each wave 3600 s; every entry Refill 600 s (13 of Wave2's with 25 s variance).
struct Wave {
    std::string name;  // Wave1, Wave2, Wave3
    uint64_t timer = 0, wave = 0, set = 0;
    double timer_s = 0;
    uint32_t kills = 0;    // its Kill count
    uint32_t entries = 0;  // its set's entries: what stands
    uint32_t counted = 0;  // of them, those its pool counts (Wave3: the 7 Lords)
};
const std::array<Wave, 3>& waves();

/// Each core's Pop socket, the one its waves stand at (t367 EVT_GBL_HARB_<REG>_CORE_VoidGate_Pop, 5 m over its Void Gate
/// socket: PROVEN). SAN's and TUR's carry the VoidGate parent's tags, ALL(HarbingerEvent.AncientPop,
/// HarbingerEvent.VoidGate); JUN's carries HarbingerEvent.Harbinger + HarbingerEvent.VoidGate, so retail's data finds no
/// socket for Jundark's waves, and make_world_events.py stands them at it by its name (the plan's D13: the placements'
/// anchor `approximation` harbinger_pop_socket, said once a run, and again at a resume: the said-once lines are not
/// saved).
inline constexpr uint64_t kJunPopSocket = 0x5429e9209ea500edULL;
inline constexpr uint64_t kSanPopSocket = 0x5429e9209e3900ebULL;
inline constexpr uint64_t kTurPopSocket = 0x5429e9209ea100ecULL;
inline constexpr std::string_view kPopApproximation = "harbinger_pop_socket";
inline constexpr double kPopOverGateCm = 500;

/// What a core objective of the Master stood that goes when the objective ends (succeeds, fails or is stopped): the sets
/// of its own ActivateSpawns entries whose DespawningStrategy is Immediate, when its bCleanupActionsOnComplete is set
/// (every core spawn of the Master is Immediate and every such objective cleans up: PROVEN). So a wave's leftovers -- the
/// creatures still up when its count is met, and the refills waiting -- go with it, before the next countdown (INFERRED
/// from the two fields; the video shows no despawn). The same reading covers every core objective that stands a set:
///  - each P1 wave: its set;
///  - P2_Slay: its commanders' set, as it ends (before P2_Timer's 120 s, not at P2's exit);
///  - P3_Spawns: its lobby sets (more than 70). It ends as P3 exits, before QuestExited, so P3's lobbies now go with the
///    log line "GBL_EVT_HAR_MSTR_CORE_P3_Spawns ended: N ..." in place of QuestExited's "N retired with
///    GBL_EVT_HAR_MSTR_CORE_P3"; the same creatures go;
///  - VoidGate_VFX (root 59): EVT_GBL_HARB_Core_VoidGate (0x5429e9170ba50001), which VoidGate_Explode's on_success
///    (SucceedObjective 59) ends. Its one entry, BP_VoidGate_C, has no Blueprint and never stands here, so nothing goes
///    today; once H3d stands the gate, it goes at the explosion.
/// The two flags do not decide it: bCleanupActionsOnComplete is set on 2708 of the data's 2711 objectives, 317 other
/// events' objectives have the same Immediate + cleanup shape (this rule leaves them as they were), and 206 objectives
/// (205 zLegacy, plus NCS_TerritoryControl_Timer) deactivate their own on_start sets in on_success / on_failure, which
/// this reading would make needless. Empty for an objective of any other event, a left-out one, or one that stands
/// nothing (a countdown, P0-P3 60, whose one ActivateSpawns names no set).
std::set<uint64_t> leftover_sets(const WorldEventCatalog& catalog, const WorldEvent& event, uint64_t quest,
                                 uint64_t objective);
/// The leftover rule's approximation, said once a run as it first takes anything (and again at a resume: the said-once
/// lines are not saved) and in `info harbinger`.
inline constexpr std::string_view kLeftoversApproximation = "harbinger_leftovers";
inline constexpr std::string_view kLeftoversNote =
    "as a core objective of the Master ends, what it stood that is still up, and its refills waiting, go with it (each "
    "P1 wave's leftovers, P2_Slay's commander, P3_Spawns' lobbies): INFERRED from its spawns' despawn Immediate with "
    "bCleanupActionsOnComplete, a flag 2708 of the data's 2711 objectives carry; no capture shows retail's";

// ---- H5a: P2's commander -----------------------------------------------------------------------------------------------

/// P2's quest (GBL_EVT_HAR_MSTR_CORE_P2, started by CORE_P2 36): its countdown (P2_Timer: Custom, awake, 120 s, succeeds on
/// its timer; its on_success reveals and activates the Slay) and its Slay (P2_Slay: Kill 1, by its set's pool, fails at
/// 7200 s; its on_start stands EVT_GBL_HARB_CORE_AncientCommander at the spawn parent Commander, the socket query
/// ALL(HarbingerEvent.Commander), spawn and despawn Immediate). CORE_P2's on_success activates VoidGate_Explode and
/// CORE_P3; its on_failure VoidGate_Explode and Victory. PROVEN: design/world-events.json, world-event-sets.json.
inline constexpr uint64_t kP2Quest = 0x5429e8ca8fc20000ULL;
inline constexpr uint64_t kP2Timer = 0x5429e91afde200ffULL;
inline constexpr uint64_t kP2Slay = 0x5429e8ca93910001ULL;
inline constexpr uint64_t kCommanderSet = 0x5429e8ca94ef0002ULL;
inline constexpr double kP2TimerS = 120;
inline constexpr double kP2SlayS = 7200;

/// One region's Ancient Commander: the entry of EVT_GBL_HARB_CORE_AncientCommander its region filter admits (H0b; entry 1
/// is the test Pall, whose filter admits no place), level 28 to 28, NoRespawn, SnapToGround, rare (npc.stature.rareSpawn).
/// It stands at its slot's Commander socket (t367), on the landscape there (within 1 cm, verra-heights.bin, 2026-11-14), and
/// its corpse rolls its class's two tables (Base_Kill_Reward_XP+Glint, Glintbound_Bezoar_Relic_Roll) and then its
/// population asset's `loot` (design/creature-loot.json population_assets; its instance has no row). PROVEN:
/// world-event-sets.json, creature-loot.json; `name` is its Blueprint's CharacterName (config/monsters/blueprints).
struct Commander {
    std::string region;      // JUN, SAN, TUR
    std::string name;        // Xiryth - The Whispering Pall, ...
    std::string class_name;  // Ancient_One_Pall_C, ...
    uint32_t key = 0;             // its entry of the commander set
    uint64_t instance = 0;        // t230: the stand's spawn_record
    uint64_t asset = 0;           // t229: the stand's definition_guid
    uint64_t socket = 0;          // its slot's Commander socket (t367)
    Vec3 at;                      // that socket's point
    uint64_t loot = 0;            // the asset's table
    std::string loot_name;   // Corrupted_Ancient_Commander_<Xiryth|Qluud|Yshara>_WorldBoss
};
const std::array<Commander, 3>& commanders();
/// The region's commander (JUN, SAN, TUR, any case); nothing for any other code.
const Commander* commander_of(std::string_view region_code);

// ---- H7a: P3's lobbies -------------------------------------------------------------------------------------------------

/// P3's quest (GBL_EVT_HAR_MSTR_CORE_P3, started by CORE_P3 58) and its steps. PROVEN (design/world-events.json):
/// P3_LootTimer (Custom, awake, shown, 10800 s, succeeds on its timer; its on_success reveals and activates
/// P3_Evacuate), P3_Evacuate (Custom, hidden, 120 s, succeeds on its timer) and P3_Spawns (Custom, awake, hidden,
/// optional, no timer). P3_Spawns' on_start holds ten ActivateSpawns: actions 0-2 stand TUR's Lobby A, B and C, 3-5
/// JUN's, 6-8 SAN's and 9 the test level's three (EVT_GBL_HARB_Core_Test_LobbyA|B|C, whose filter admits no place), each
/// set at the spawn parent LobbyA | LobbyB | LobbyC (ALL(HarbingerEvent.Lobby<X>), 200 m), spawn and despawn Immediate;
/// every slot places all of them and the region filters (H0b) leave a run its own region's nine groups (`lobbies`). P3
/// completes once its LootTimer and Evacuate succeed (the rest is optional), so P3_Spawns ends as P3 exits and the
/// lobbies go with it (`leftover_sets`, H4): 10920 s after P3 starts, or at a stop.
inline constexpr uint64_t kP3Quest = 0x5429e918cd750000ULL;
inline constexpr uint64_t kP3LootTimer = 0x5429e918df0e0008ULL;
inline constexpr uint64_t kP3Evacuate = 0x5429e91b0d5b0115ULL;
inline constexpr uint64_t kP3Spawns = 0x5429e91c906b0025ULL;
inline constexpr double kP3LootS = 10800;
inline constexpr double kP3EvacuateS = 120;
/// The lobbies' NamedKill objectives (A, B, C: Kill 1 by ALL(npc.stature.rareSpawn, HarbingerEvent.Lobby<X>), hidden,
/// optional, not awake; each one's on_success activates its lobby's Chest). Nothing in the data activates one: each id is
/// named only in P3's objective list (PROVEN: design/world-events.json). So they stay dormant, as in retail, and the
/// named rares below are plain lobby rares whose kills count for nothing more.
inline constexpr std::array<uint64_t, 3> kP3NamedKills = {0x5429e91f6cce012dULL, 0x5429e91f75a6016aULL,
                                                          0x5429e91f75a8016bULL};

/// Every lobby entry: level 28 to 28, Refill 300 s with no variance; the Ancient Lord of Lobby B Refill 1800 s; the
/// Hoarders of Lobby A Refill 600 s. PROVEN: world-event-sets.json, every region's 89/87/91 entries.
inline constexpr int32_t kLobbyLevel = 28;
inline constexpr double kLobbyRefillS = 300, kLordRefillS = 1800, kHoarderRefillS = 600;

/// One region's lobby: the P3_Spawns action that stands it, its Lobby<X> socket and what stands there. PROVEN
/// (world-event-sets.json; t367 for the sockets): JUN A 9 sets / 25 entries, B 7 / 27, C 8 / 37; SAN 8 / 22, 7 / 28,
/// 8 / 37; TUR 9 / 26, 7 / 28, 8 / 37. Each placement's anchor is that socket plus its spawn's offset (yaw 0), and its
/// entries the anchor plus their offsets, but TUR Lobby B's entry 5 (`kTurStraySet`, the plan's D14). The named rare is
/// a class choice of its entry, weight 1 against the plain class's 3 (1 in 4, the book's weighted draw: Silent Maw,
/// Devourer of Wills, Emprisa on two entries, Bsaomat, Tonchar, Skikrow), but Lobby B's Ancient Lord, whose one choice
/// is the rare (Jijurix, Reviex, Inibre: always). Each rare choice is its own population asset (PA_<REG>_Harbinger_...
/// _RareSpawn_<Name>), npc.stature.rareSpawn, and stands with rare_spawn. Lobby A's Hoarders: JUN's one and SAN's two
/// draw Hoarder1_C (weight 1) or Prop_Hoarder_Chest_C (weight 2, no Blueprint: nothing stands, `kHoarderPropApproximation`);
/// TUR's two (TUR_Harbinger_Lobby_A_Chests) are Hoarder_C.
struct Lobby {
    std::string region;  // JUN, SAN, TUR
    char letter = 'A';        // A, B, C: the spawn parent Lobby<letter>
    int action = 0;           // its ActivateSpawns in P3_Spawns' on_start
    uint64_t socket = 0;      // the region's Lobby<letter> socket (t367)
    Vec3 at;                  // that socket's point
    uint32_t sets = 0, entries = 0;  // its sets, and their placed entries (every one its region's filter admits)
    uint32_t lords = 0;              // of them, the Ancient Lord (Refill 1800 s)
    uint32_t hoarders = 0;           // of them, the Hoarders (Refill 600 s)
    std::string rare;           // its named rare (the rare choice's display name)
    uint32_t rare_entries = 0;       // the entries that can draw it
    bool rare_always = false;        // the Lord's: its only choice
};
const std::array<Lobby, 9>& lobbies();
/// The region's lobby (JUN, SAN, TUR, any case; A, B or C); nothing for any other.
const Lobby* lobby_of(std::string_view region_code, char letter);
/// A placement anchor's spawn parent's lobby: "LobbyA" -> 'A', "LobbyB" -> 'B', "LobbyC" -> 'C'; 0 for any other.
char lobby_letter(std::string_view parent);
/// The sets of P3_Spawns' placements for `slot` at the spawn parent Lobby<letter> whose filter admits the placement's
/// place (WorldEventSets::admits): what that lobby stands in that slot's run. The test level's sets are never among
/// them.
std::vector<uint64_t> lobby_sets(const WorldEventSets& sets, std::string_view slot, char letter);

/// The generator's approximation on TUR Lobby B's entry 5 (the placed entry's `approximation`, the plan's D14), said
/// once a run as it stands, and in `info harbinger`.
inline constexpr std::string_view kAbsoluteOffsetApproximation = "harbinger_absolute_offset";
/// Lobby A's Hoarder mix (JUN, SAN): 2 in 3 draws are the chest prop, whose class has no Blueprint, so the server
/// refuses it and its slot is down for the run (1 in 3 stands a Hoarder; one that stood and died draws again at its
/// refill). What retail stands for the prop is UNKNOWN; said once a run as one is refused, and in `info harbinger`.
inline constexpr std::string_view kHoarderPropApproximation = "harbinger_hoarder_prop";
inline constexpr std::string_view kHoarderPropClass = "Prop_Hoarder_Chest_C";
inline constexpr std::string_view kHoarderPropNote =
    "Lobby A's Hoarder mix draws Hoarder1_C (weight 1) or Prop_Hoarder_Chest_C (weight 2); the prop's class has no "
    "Blueprint, so it stands nothing and its slot stays empty for the run (retail's odds kept; what retail stands for the "
    "prop is UNKNOWN)";

// ---- H8a: P3's Blood Hoard chests ---------------------------------------------------------------------------------------

/// The three Chest objectives of P3 (A, B, C). PROVEN (design/world-events.json): GBL_EVT_HAR_MSTR_CORE_P3_Lobby<X>_Chest,
/// Interact (its ICD the chest's), count 1, awake, hidden (hidden_tracker_map 2), optional, no timer; markers
/// SpecificLocations, min radius 5000 cm; on_start one ActivateSpawns of its set at the spawn parent Chest<X>
/// (marker_at_socket, marker_override TUI_Icon_Map_RewardObj, despawn Immediate), cleanup_actions_on_complete. Each
/// one's NamedKill would activate it too; those stay dormant (`kP3NamedKills`), so P3's start alone does.
inline constexpr std::array<uint64_t, 3> kP3Chests = {0x5429e91f6fc2012eULL, 0x5429e91f75ac016cULL,
                                                      0x5429e91f75ad016dULL};
/// Their sets, EVT_GBL_HARB_Core_BloodHoard_ChestA | B | C, in the same order (no filter: every slot places them at its
/// own region's sockets).
inline constexpr std::array<uint64_t, 3> kChestSets = {0x5429e91dd70901a1ULL, 0x5429e92f3e440143ULL,
                                                       0x5429e92f3e510144ULL};
/// The chest's interaction, PROVEN (world-event-sets.json): ICD_EVT_GLB_0000_BloodHoard_Chest<X> (one a letter) with
/// PID_EVT_GLB_0000_BloodHoard_Chest, radius 300 + tolerance 30 cm, a 60 s channel, busy 0.9 s, not single use;
/// responses ApplyEffect Blood Mark (0x5429e91efc3a0003, twice) and GiveItem, rewards 0x5429e91b36420001 and
/// 0x5429e92081ec0000 (H8b's).
inline constexpr uint64_t kChestInteraction = 0x5429e91ef9c90001ULL;
inline constexpr double kChestChannelS = 60;

/// One region's chest: its objective, set, socket and point. PROVEN (world-event-sets.json P3's Chest placements per
/// slot; the sockets t367 EVT_GBL_HARB_<REG>_CORE_Chest<X>, each placement's parent socket and point).
struct Chest {
    std::string region;  // JUN, SAN, TUR
    char letter = 'A';        // A, B, C: the spawn parent Chest<letter>
    uint64_t objective = 0;   // kP3Chests
    uint64_t set = 0;         // kChestSets
    uint64_t socket = 0;      // the region's Chest<letter> socket
    Vec3 at;                  // that socket's point: where it stands
    double yaw_deg = 0;
    uint64_t component_def = 0;  // its ICD
};
const std::array<Chest, 9>& chests();
/// The region's chest (JUN, SAN, TUR, any case; A, B or C); nothing for any other.
const Chest* chest_of(std::string_view region_code, char letter);
/// 'A', 'B' or 'C' for one of the three Chest objectives; 0 for any other.
char chest_letter(uint64_t objective);

/// What the chests stand as (config/world-events.json harbinger_chests).
///  - StandIn: Event_RewardCache_KaelarRVR_C in M3's reward-chest open, stood and pressed live, with the Blood Hoard's
///    own ICD and PID in it. Its IC, actor, Root and lid blocks are pkt345's bit for bit but those two 64-bit ids
///    (test_event_reward_wire `test_blood_hoard_open`); the whole open is M3's builder's, which differs from pkt345 by
///    the sixth export entry (the IC's class) and, live, the viewer's two maps (net/emitters/event_chest_emitter.h).
///    The client draws a reward chest, not the Blood Hoard's reliquary, and its class default's map registration
///    (MapRegistration_Event_Rewards, which the Blood Hoard's Blueprint empties) may draw "Claim Your Reward" (UNKNOWN;
///    an approximation, said once a run).
///  - Own: EVT_GLB_0000_BloodHoard_Chest_C in the same open. Its parent chain (GM_Event_Reward_Chest_C, then the native
///    TrackedInteractableActor, the stand-in's parent too) adds no replicated property or function (PROVEN: the
///    cooked exports, config/monsters/blueprints), so its class checksum is the stand-in's (INFERRED from UE's net
///    class cache). Its Blueprint adds an InteractableComponent of its own ("Interactable", whose OnInteractSuccess its
///    graph binds) beside the dynamic one the open names, so which one the client's F presses is UNKNOWN (an
///    approximation, said once a run). No capture of it exists.
///  - Off: none stands (the slot is down, said once a run), as before H8a.
/// In both standing modes the open sends yaw 0 (Root's RelativeRotation and the spawn transform, as pkt345), not the
/// socket's `Chest::yaw_deg`: `kChestYawNote`.
enum class ChestMode { StandIn, Own, Off };
/// "stand_in", "own", "off" (any case); nothing for any other word.
std::optional<ChestMode> chest_mode(std::string_view word);
std::string_view chest_mode_word(ChestMode mode);
inline constexpr std::string_view kStandInChestClassPath =
    "/Game/DesignAssets/Quests/BaseObjects/Event_RewardCache_KaelarRVR.Event_RewardCache_KaelarRVR_C";
inline constexpr std::string_view kBloodHoardChestClassPath =
    "/Game/DesignAssets/Interactables/Event/EVT_GLB_0000_BloodHoard_Chest.EVT_GLB_0000_BloodHoard_Chest_C";
/// The class the server opens a chest as under `mode` (EventStand::open_class_path); empty for Off.
std::string_view chest_open_class(ChestMode mode);

inline constexpr std::string_view kChestStandInApproximation = "harbinger_chest_stand_in";
inline constexpr std::string_view kChestStandInNote =
    "P3's Blood Hoard chests stand as Event_RewardCache_KaelarRVR_C (M3's reward-chest open, its blocks retail's "
    "pkt345 but the ICD and PID) with their own ICD and PID, so a client draws a reward chest where retail draws the "
    "Blood Hoard's reliquary, and the stand-in's class default keeps the map registration MapRegistration_Event_Rewards "
    "(\"Claim Your Reward\") that the Blood Hoard's Blueprint empties: whether a client draws it from the class is "
    "UNKNOWN; nothing opens them yet (their 60 s channel is H8b)";
inline constexpr std::string_view kChestOwnApproximation = "harbinger_chest_own";
inline constexpr std::string_view kChestOwnNote =
    "P3's Blood Hoard chests stand as their own class EVT_GLB_0000_BloodHoard_Chest_C in M3's reward-chest open: its "
    "class checksum the stand-in's is INFERRED, and its Blueprint's own InteractableComponent (whose OnInteractSuccess "
    "its graph binds) stands beside the open's dynamic one, so which one F presses is UNKNOWN; nothing opens them yet "
    "(their 60 s channel is H8b)";
inline constexpr std::string_view kChestYawApproximation = "harbinger_chest_yaw";
inline constexpr std::string_view kChestYawNote =
    "P3's Blood Hoard chests all face yaw 0 on a client: M3's open writes Root's RelativeRotation and the spawn "
    "transform as zero (pkt345's chest is unrotated), so their sockets' yaws (JUN -130, -170, 0; SAN 0, 140, -40; TUR "
    "-160, -180, 0) reach the book's stand but not the wire; a rotated open is not proven against any capture";
inline constexpr std::string_view kChestMarkerApproximation = "harbinger_chest_marker";
inline constexpr std::string_view kChestMarkerNote =
    "each Blood Hoard chest is marked by a plain 5000 cm circle on the map (its objective's least radius), though its "
    "objective is hidden; retail marks it with the reward icon TUI_Icon_Map_RewardObj (marker_override, Harbinger H2, "
    "not built), and as the Void Gate's objective of the same marker rule went out with radius 0 (EmberSpring pkt476), "
    "retail's chest marker is INFERRED to be radius 0 plus the icon; the circle is drawn at the chest's point as P3 "
    "starts, before the chest stands, and kept while its objective counts, so it stays if the stand fails or a GM "
    "despawns the chest";

}  // namespace aoc::dynamic_events::harbinger
