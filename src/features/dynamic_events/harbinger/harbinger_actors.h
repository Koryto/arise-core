#pragma once

// Harbinger H3a: retail's ExecuteNPCBlueprintFunction actions on the Master's actors, kept as each run's own state.
// Nothing stands for those actors here yet and nothing of this goes to the client (H3b-H3d will); `status` shows it.
//
// What the data asks (PROVEN: design/world-events.json, 40 actions, 19 distinct command lines with their pop filter):
//  * 31 in the Master's core objectives -- InitialWarning HarbingerVFX_SetBuildUp 10; CORE_P0 HarbingerVFX_SetStart True;
//    each P1 countdown VoidGateVFX_Startup and HarbingerVFX_SetBuildUp (900, then 120 and 120); each P1 wave
//    VoidGateVFX_Active and HarbingerVFX_SetWave, True on its start and False on its success; P2_Timer Startup 120 and
//    BuildUp 120; P2_Slay HarbingerVFX_SetBoss True and VoidGateVFX_Active True on its start, SetBoss False,
//    VoidGateVFX_Active False and HarbingerVFX_SetBossDefeated True on its success; CORE_P3 SetDoorActive False on its
//    start and True on its success and on its failure; Victory HarbingerVFX_SetStart False. VoidGateVFX_* with pop
//    filter Everything, the rest WorldPopOnly.
//  * 9 in the spread's geyser objectives (SetGeyserActive True | False, ExplodeGeyser; ContextPopOnly). The spread never
//    runs here (H0); a geyser command is skipped as spread wherever it comes from.
//
// What each function does (PROVEN: the cooked Blueprints' bytecode -- `design generator BP_VoidGate`,
// `BP_VFX_Harbinger_Event` and `BP_Harbinger_BlockingDoor` with --paks at the game's Content/Paks, read 2026-11-20 --
// and their class defaults from the 2026-11-13 exports: the tool cannot read these CDOs, their schema starts with the
// native Actor's properties):
//  * Each is a BlueprintCallable taking `args` (TArray<FString>) that reads args[0] alone and does nothing when there is
//    none (Array_IsValidIndex). A flag is EqualEqual_StriStri(args[0], "True"): "True" in any case is true, any other word
//    false. A number is Conv_StringToDouble(args[0]). Each calls Actor.FlushNetDormancy, sets its property, marks it
//    dirty by its RepIndex (MarkPropertyDirtyFromRepIndex), calls its OnRep and flushes the dormancy again (INFERRED from
//    those calls: the actors may sit dormant between writes; their NetDormancy default is not read here -- H3b's
//    question).
//  * BP_VoidGate_C: VoidGateVFX_Startup -> VFX_Startup (double, RepIndex 13; OnRep sets the Niagara VFX_Duration),
//    VoidGateVFX_Active -> VFX_Active (bool, 14).
//  * BP_VFX_Harbinger_Event_C (bAlwaysRelevant): HarbingerVFX_SetStart -> Start (13), SetWave -> Wave (14), SetBoss ->
//    Boss (15), SetBossDefeated -> BossDefeat (16), SetBuildUp -> BuildUpLerp (double, 17).
//  * BP_Harbinger_BlockingDoor_C: SetDoorActive -> DoorClosed (13); UpdateDoorClosedState hides the door when it is not
//    closed and sets its box's collision QueryAndPhysics when closed, none when open. So SetDoorActive False at P3's start
//    opens the doors and True closes them again.
//  * Defaults: every property 0 / false but DoorClosed, true (the door's class default).
//  * The build-up: the server writes the ramp's length in seconds into BuildUpLerp. Only ReceiveTick moves anything, and
//    only without authority (on a client): while BuildUpTime < BuildUpLerp it adds DeltaSeconds to BuildUpTime and sets
//    NS_Event_BuildUp's Event_BuildUp_Lerp to SafeDivide(BuildUpTime, BuildUpLerp); once BuildUpTime is not below the
//    length it deactivates NS_Event_BuildUp (when active). The server never ramps anything (so H3d writes the length
//    once, not a 1 Hz ramp). Nothing in the cooked graph puts BuildUpTime back to 0: OnRep_BuildUpLerp is empty, and
//    OnRep_BuildUp, which does (and activates the effect), is called by nothing and names no property -- the package's
//    names hold BuildUpLerp and BuildUpTime, no BuildUp. So on a client that holds the actor BuildUpTime only grows: the
//    warning's 10 ramps from 0, P1_Timer1's 900 from about 10, and the later 120s (P1_Timer2, P1_Timer3, P2_Timer)
//    find it past them -- no ramp, the effect off (PROVEN: the cooked graph; a native override aside).
//    `build_up_time` and `build_up_progress` mirror that client for `status` (INFERRED: a client that held the sky's
//    actor from the run's first write and ticked throughout); the mirror ends a ramp at exactly its length, where the
//    client's last tick overshoots it by under a frame.
//  * A command is its function's name, then its arguments, split on spaces; the name is matched without case, as an
//    FName is (INFERRED: the native side of ExecuteNPCBlueprintFunction is not in the Blueprints).
//  * The pop filters (INFERRED, the plan's reading): Everything reaches the run's own sets and the world groups in its
//    slot, WorldPopOnly the world groups in its slot, ContextPopOnly the run's own sets. Each function exists on one class
//    alone, so the state is kept by class.
//
// Pure: no server type.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events::harbinger {

/// Loads the Blueprint actor function dispatch table from `design/harbinger-rules.json`.
void load_actor_functions(const std::filesystem::path& path);

/// The actor a function is on.
enum class Actor { VoidGate, EventVfx, Door, Geyser };

/// One function the Master's data calls: its name, its class, the replicated property it writes (PROVEN, above), and
/// whether that property is a number (Conv_StringToDouble) or a flag (EqualEqual_StriStri with "True"). A geyser
/// function is the spread's: no class or property is read for it here.
struct ActorFunction {
    std::string name;
    Actor actor = Actor::VoidGate;
    std::string class_name;  // BP_VoidGate_C, BP_VFX_Harbinger_Event_C, BP_Harbinger_BlockingDoor_C
    std::string property;    // VFX_Startup, ...; empty for a geyser
    bool number = false;
    int rep_index = 0;  // its MarkPropertyDirtyFromRepIndex (PROVEN), for H3b's handle table; 0 for a geyser
};
const std::array<ActorFunction, 10>& actor_functions();
/// The function of that name, any case; nothing for any other.
const ActorFunction* actor_function(std::string_view name);

/// A command line split: its first word the function, the rest its arguments (runs of spaces are one).
struct ActorCommand {
    std::string function;
    std::vector<std::string> args;
};
ActorCommand parse_command(std::string_view command);

enum class PopFilter { Everything, WorldPopOnly, ContextPopOnly };
/// Everything, WorldPopOnly, ContextPopOnly (any case); nothing for any other word.
std::optional<PopFilter> pop_filter(std::string_view word);
/// What it reaches (INFERRED): "the run's own sets and the world groups in its slot", ...
std::string_view pop_filter_reach(PopFilter filter);

/// One run's actor state: what the server would hold on each actor class it calls. Times are synchronized seconds.
struct ActorState {
    double gate_startup = 0;      // BP_VoidGate_C VFX_Startup
    bool gate_active = false;     // BP_VoidGate_C VFX_Active
    bool start = false, wave = false, boss = false, boss_defeat = false;  // BP_VFX_Harbinger_Event_C
    double build_up = 0;          // BP_VFX_Harbinger_Event_C BuildUpLerp: the client's ramp's length, s
    std::optional<double> build_up_at;  // when the server last wrote BuildUpLerp
    double build_up_time = 0;     // the client's BuildUpTime as mirrored, at build_up_at (it only grows: never reset)
    bool door_closed = true;      // BP_Harbinger_BlockingDoor_C DoorClosed (its class default)
    uint32_t calls = 0;           // commands that reached an actor (whether or not they changed it)
    uint32_t spread = 0;          // geyser commands skipped
    bool operator==(const ActorState&) const = default;
};
/// Whether every actor property is its default (the counts aside).
bool at_defaults(const ActorState& state);
/// Every actor property back to its default; the counts kept.
void reset(ActorState& state);

/// The client's BuildUpTime as the server mirrors it (the header): what it was at the last write, plus the time since
/// while it was below BuildUpLerp, never past it.
double build_up_client_time(const ActorState& state, double now);
/// Whether that client ramps the current length: its BuildUpTime was below it at the write. A later length its
/// BuildUpTime is past already (a 120 after a 900) never ramps: NS_Event_BuildUp goes off.
bool build_up_ramps(const ActorState& state);
/// The client's build-up ramp as the server mirrors it: 0 before any build-up (or one of length 0), else its
/// BuildUpTime over the length, 1.0 exactly from the ramp's end on, and 1.0 for a length it was past at the write.
double build_up_progress(const ActorState& state, double now);

/// What a command did.
struct Dispatched {
    enum class Kind {
        Set,         // a property took a new value
        Same,        // it held that value already
        NoArgument,  // no args[0]: the Blueprint does nothing
        Spread,      // a geyser command: skipped
        Unknown,     // no function of that name on the three classes
    } kind = Kind::Unknown;
    const ActorFunction* function = nullptr;
    std::string line;  // for the log: "BP_VFX_Harbinger_Event_C Start false -> true" and the like
};
/// Runs one command line with its pop filter at `at` on the state. A pop filter that is none of the three is said in the
/// line and changes nothing else.
Dispatched dispatch(ActorState& state, std::string_view command, std::string_view filter, double at);

/// "Void Gate VFX_Startup 900, VFX_Active on; sky Start on, Wave off, Boss off, BossDefeat off, BuildUpLerp 900 (ramp
/// 37 %); doors closed"; a length the client's BuildUpTime is past: "BuildUpLerp 120 (no ramp: the client's BuildUpTime
/// is 312 s already)".
std::string describe(const ActorState& state, double now);

/// `!worldevent ff`: the run's times come `seconds` sooner.
void fast_forward(ActorState& state, double seconds);

/// For the state file (the Master's `resumed_runs` row), its time on the wall clock (`wall_minus_sync`); `restore` turns
/// it back, and reads null (a row an earlier build wrote) as the defaults. A key of the wrong type (a hand-edited or
/// damaged file) never throws: it takes its default and is named in `unread`.
nlohmann::json save(const ActorState& state, double wall_minus_sync);
ActorState restore(const nlohmann::json& saved, double wall_minus_sync, std::vector<std::string>* unread = nullptr);

/// Said once a run as its first command reaches the state, and in `info harbinger`.
inline constexpr std::string_view kActorsNote =
    "Approximation: ExecuteNPCBlueprintFunction is kept as the run's actor state only (Harbinger H3a) -- the Void Gate's "
    "VFX_Startup and VFX_Active, the sky's Start, Wave, Boss, BossDefeat and BuildUpLerp, the doors' DoorClosed -- with no "
    "actor standing for them and nothing sent to the client (H3b-H3d); the pop filters' reach is INFERRED; `status`'s "
    "build-up ramp mirrors a client that held the sky's actor from the run's first write (its BuildUpTime never reset, "
    "as the cooked graph has it)";

/// Said once a run as it ends: the reset `finish` makes (state only).
inline constexpr std::string_view kActorsEndNote =
    "Approximation: the run's actors go back to their class defaults as it ends (Harbinger H3a) -- retail's lists never "
    "reset them (no command sets BossDefeat False), whether retail spawns them again for its next run is UNKNOWN, and a "
    "client's BuildUpTime is reset by nothing in the cooked graph; state only, nothing sent";

/// Said once a run at the first GM stage jump of the Master (a phase word or a raw stage).
inline constexpr std::string_view kActorsJumpNote =
    "Approximation: a GM stage jump ends the stages it passes without their on_success or on_failure lists, so their "
    "ExecuteNPCBlueprintFunction calls never run -- after `stage harbinger p2` from a wave the sky's Wave stays on to the "
    "run's end, and the gate's VFX_Active until P2_Slay's success turns it off (to the run's end when the jump passes "
    "P2_Slay too); Harbinger H3a, state only, nothing sent";

/// Said as a resumed Master row has no actor state (a build before H3a wrote it, or a key that is not an object).
inline constexpr std::string_view kActorsResumeNote =
    "Approximation: its saved row holds no actor state (a build before Harbinger H3a wrote it), so its actors start at "
    "the class defaults whatever its phase -- the doors closed, every VFX off, no build-up -- until a later function "
    "writes them; state only, nothing sent";

}  // namespace aoc::dynamic_events::harbinger
