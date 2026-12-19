#pragma once
// One AFK fishing session (docs/fishing.md "The cycle"): the pure state machine fishing.inl drives on the combat
// tick. No GameServer, no wire, no clock of its own -- every time is the caller's synchronized_seconds() -- so
// test_fishing_session can run retail's own cycles through it.
//
//   t0  confirm (cooldown, Fishing_Buff)                                     Waiting
//       loop_complete_at = t0 + D + extra
//   L   the item jumps to LoopEnd (the bite and the reel-in)                  Reeling
//       result_at = L + reel
//   R   the result: the rod -1, the roll, the fish into the bags, the XP     Waiting
//       cycle start = L ("jump", the default) or R ("result"); next loop_complete_at = start + D + extra
//   E   an end condition, a second press or the client: AbilityEnd          Ending
//       end_item_at = E + end_item_delay
//   I   the use's item again with no montage; the session is over
//
// D is the gathering duration (15 s base through Artisan_Gathering_Fishing_Speed); extra is the wait the
// record's `RandIntRange(1,100) == 1` adds, rolled `loop_evaluations_per_second` times a second (INFERRED rate).
// End conditions are checked first, in every phase but Ending, in this order: dead, moving, in combat, the rod
// taken off, the rod broken, fishing switched off (Economy_Fishing_Cancel and _Durability_Cancel).
#include "world/fishing/fishing_settings.h"

#include <cstdint>
#include <random>
#include <string>

namespace aoc::world::fishing {

enum class Phase { Waiting, Reeling, Ending };
enum class Step { None, LoopComplete, Result, End, EndItem };

const char* phase_name(Phase phase);

struct Session {
    std::string client_key, character_id, character_name;
    uint64_t interaction_id = 0, zoi_id = 0;
    std::string interaction_name, region, zoi_name;
    std::string rod_instance_id;
    uint64_t rod_item_id = 0;
    std::string rod_name;
    int rod_tier = 0, player_tier = 0;
    bool rod_durable = true;          // false: the rod has no creation state, so nothing wears it down
    double duration = 15.0;           // D, re-evaluated by the caller each cycle
    Phase phase = Phase::Waiting;
    double started_at = 0;            // the confirmation
    double cycle_started = 0, jump_at = 0, loop_complete_at = 0, result_at = 0, end_item_at = 0;
    double last_extra = 0;            // the extra wait the current cycle drew, for the log
    uint32_t cycles = 0, catches = 0;
    int64_t fishing_xp = 0;
    float rod_start = 0, rod_now = 0;
    std::string end_reason, end_section;
};

/// What the server knows this tick (fishing.inl `tick_fishing` fills it in).
struct Conditions {
    bool dead = false;
    bool moving = false;        // already filtered by the caller: a move after the press and its grace
    bool in_combat = false;
    bool rod_worn = true;       // slot 35 still holds the rod the session started with
    float rod_durability = 1.0f;
    bool enabled = true;        // config/fishing.json `enabled`
};

/// What `Clock::due` asks the caller to do now. `reason`/`section` are set for End.
struct Due {
    Step step = Step::None;
    std::string reason, section;
};

class Clock {
public:
    /// The failed evaluations before the first success of a `percent` % roll, times 1/`per_second`: a geometric
    /// draw, k = floor(ln U / ln(1 - p)) with U uniform on (0, 1]. Mean (1-p)/p / per_second -- 6.6 s at 1 % and
    /// 15 Hz. A multiple of 1/per_second, and 0 is possible. 0 for p >= 100 %.
    static double extra_wait(std::mt19937& rng, double percent, double per_second);
    /// Phase Waiting from a cycle start.
    static void schedule(Session& s, double cycle_start, double duration, double extra);
    /// What is due at `now`: an end condition first (End), then the phase's own step. Nothing is checked in
    /// Ending but the end item's time.
    static Due due(const Session& s, const Conditions& c, const FishingSettings& settings, double now);
    /// The jump to LoopEnd went out at `now`: phase Reeling, the result `reel` seconds later.
    static void after_loop_complete(Session& s, double now, double reel);
    /// The result was settled at `now`: phase Waiting, the next cycle from the jump (or from `now`).
    static void after_result(Session& s, double now, double next_duration, double extra, bool restart_at_result);
    /// The jump to an end section went out at `now`: phase Ending, the end item `delay` seconds later.
    static void after_end(Session& s, double now, double delay, std::string reason, std::string section);
};

}  // namespace aoc::world::fishing
