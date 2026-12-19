#pragma once
// The text for every `[Timing]` log line this server adds beside its
// existing `[Combat]` ones (docs/timing-log.md): why a use was refused, what
// is left of a cooldown, how a tick measured against its own schedule, and
// how far a hold was charged; and the clock a sweep's tick line is measured
// on (`SweepClock`).
//
// Text and that clock, snprintf only. `[Timing]` lines go out through spdlog
// like everything else in this server; what lives here is only the strings, so a
// test can link this pair alone and check them without pulling in spdlog,
// fmt or a server (docs/code-conventions.md, "Splitting src/net/game_server/
// game_server.h"). The bodies are in timing_log.cpp: this header reaches
// game_server.h, and rewording one line must not rebuild every server
// translation unit.
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace aoc::abilities {

/// Why a use was refused, one value per gate `handle_ability_trigger` walks
/// through (net/game_server/game_server.h) and `may_use`/`pay_for_use`
/// (net/game_server/game_server_abilities.inl).
enum class Refusal {
    Dead,           // the character is dead
    NotInLoadout,   // the trigger names no ability this character knows
    Locked,         // a lock or a stun stands on the character
    Cooldown,       // no charge left
    Requirement,    // the ability's own activation requirement failed
    Weapon,         // the wrong weapon is drawn for it
    Queued,         // another use is already queued
    Cost,           // a pool has nothing left to pay with
    Unpriced,       // the ability's own cost could not be evaluated
    DiedPaying,     // a Health cost took the last point
    NoAnimation,    // the animation gate refused to begin it
    NoTarget,       // a `!cast` aimed at a creature that is not there
};

/// A short, stable word for each reason -- what a test plan greps the log
/// for. Never "cannot": that word is `[Combat]`'s, not `[Timing]`'s.
const char* reason_text(Refusal reason);

/// A refusal's own words, "Muffz refused Frostbolt: cooldown". No `ability`
/// is a use that names none this server can read: a corpse's trigger is not
/// decoded at all, and one the loadout does not know decodes to nothing
/// (AbilityTriggerCodec::decode answers std::nullopt), so there is no id to
/// label -- it reads "an ability", never a guess.
///
/// Every `[Timing]` refusal line starts with this, the gates that add a
/// detail (", locked by ...", ", starts in N ms") after it, so the words a
/// test plan greps for are built in one place.
std::string refused_text(const std::string& who, const std::optional<std::string>& ability, Refusal why);

/// What is left of a cooldown: "3.2s, 0 of 2 charges". A negative `left_s` --
/// the refill moment has already passed and the tick that notices has not
/// run yet -- reads as none left, not as a time before now.
std::string cooldown_left_text(double left_s, int32_t charges, int32_t max);

/// What a use could not pay: "cost 114 Mana, have 40". Rounded to whole
/// points, as the pools show them.
std::string cost_short_text(double needed, const std::string& stat, double have);

/// When the next charge comes back, in seconds from `now`. A window that
/// already runs answers its own `refill_at`. Before one runs -- a use whose
/// cast has not finished, its cooldown put off to the cast's end (`due_at`
/// still ahead) -- `refill_at` is still 0, and the charge is back one
/// cooldown after that end: Frostbolt pressed again 0.5 s into its cast read
/// "0.0s, 0 of 1 charges" with ~13 s to go.
double charge_back_in(double refill_at, double due_at, double seconds, double now);

/// A window filling again: "ready after 8.0s measured (expected 8.0s)". The
/// charges come back one cooldown each, back to back from the window's
/// anchor, so the expectation is the charges spent in it times one
/// cooldown -- not the pool's maximum, which read one Firebolt of three as
/// "expected 24.0s".
std::string ready_text(double measured, int32_t spent, double seconds);

/// One tick's measurement against its own schedule: "tick 2 of 5, first"
/// with nothing before it, or "tick 2 of 5, 205 ms since previous (expected
/// 200 ms, +5 ms)" once there is something to measure against. `n` of zero
/// or less is a clock with no fixed count of ticks -- a status effect's --
/// and drops the "of n" rather than print one.
std::string tick_text(int i, int n, std::optional<double> since_previous, double expected);

/// A held ability's charge, 0..100%. The ratio is already clamped to 0..1 by
/// the one caller that has one (`GameServer::charge_held_damage`).
std::string charge_text(double ratio);

/// What a heal or a restore gave, for the `[Gain]` line (issue #21, round 9:
/// "not sure if Jest healed", "can't tell if it gave mana"): "Muffzz +0
/// Health from Bard_Misc_QuickWit through Bard_QuickWit_Apply (asked 50, the
/// rest past the maximum)". `gained` is what the pool actually moved and
/// `asked` what the hit wanted. The note is added only when at least half a
/// point was lost to the maximum, so a full Bard reads as full rather than as
/// a heal that failed.
std::string gain_text(const std::string& who, double gained, double asked, const std::string& stat,
                      const std::string& from);

/// A refusal reason, said once per ability until it changes or `clear()`s.
///
/// The client offers a use about every 30 ms while its key is down, and a
/// gate that refuses one -- a lock, no charge left, a use already queued --
/// refuses the next the same way; without this each would write the same
/// line thirty times a second. A held ability's own repeats never reach a
/// gate (`handle_ability_trigger` returns before them) and are not said
/// through this: their one line is `HoldRepeats`' (abilities/held_drain.h).
struct RefusalOnce {
    uint64_t ability = 0;
    std::optional<Refusal> reason;

    /// Whether this refusal is worth saying: the first time, or the first
    /// time it differs from the one said last (a different ability, or the
    /// same ability meeting a different gate).
    bool say(uint64_t ability_id, Refusal why);
    void clear() { ability = 0; reason.reset(); }
};

/// When each window of each ability's sweep last ticked, for the tick line's
/// "since previous" (`GameServer::sweep_tick`).
///
/// Keyed by ability and hit key, because a hit key is only a window's number
/// inside its own ability: Prismatic Beam's two merged windows are keys 11
/// and 1, and another ability's key 1 is not the beam's. A use that is
/// accepted restarts its own ability's windows only -- clearing every clock
/// made a Frostbolt queued 1 s into Prismatic Beam turn the beam's next
/// ticks into "first" (second review of MR !39).
class SweepClock {
public:
    using Clock = std::chrono::steady_clock;

    /// Seconds since this window last ticked, none the first time; `now` is
    /// kept as its last tick either way.
    std::optional<double> tick(uint64_t ability_id, int hit_key, Clock::time_point now);

    /// A new use of `ability_id`: its windows start over, every other
    /// ability's keep running.
    void restart(uint64_t ability_id);

private:
    std::map<std::pair<uint64_t, int>, Clock::time_point> last_;
};

}  // namespace aoc::abilities
