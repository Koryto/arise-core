#pragma once
// The clock a held ability's cost runs on (abilities/ability_cost.h, `drains`).
//
// Sprint does not cost anything at the press. It costs while it is held, in
// discrete steps on a fixed tick: retail's Stamina moved by exactly 2.5 every
// 0.25 s in `blink_instant_cast_lightningstrike.pcap` -- 20 steps, mean
// 0.251 s apart, pkt#175 to #655 (pcaps/mage_combat_ability_rotation.zip) --
// and at 0.244 s and 0.249 s apart in the two captures beside it. Every
// delta is one whole step, so it is not a rate times the time since the last
// packet; it is a clock, and this is that clock with nothing else in it.
//
// The design writes the same clock into `General_Sprint_StaminaDrain`:
// `tick_timer` 0.25 and `ignore_initial_tick` true
// (design/effect-records.json:14310). So the first tick falls 250 ms after
// the press, not at it. Retail's captures have not settled which, and the
// record is a better witness than a guess (docs/open-defects.md).
//
// A drain is kept apart from `HeldAbility` (animation_gate.h). That is one
// slot, the ability the client is repeating right now, and the next held
// ability overwrites it; retail went on draining Sprint straight through a
// Blink and a Lightning Strike in the same capture. So a drain is its own
// entry, one per ability, and it ends on what ends a drain -- the release,
// naming the use by its instance -- rather than on the repeats stopping.
//
// Nothing in here knows about the wire, the pools or the design catalogs. It
// is the schedule and the few decisions the server takes around it -- what a
// release ends, what counts as moving, when Stamina may regenerate again --
// so that `test_held_drain` can run every one of them with a fake clock
// rather than only the part that was easy to lift out.
#include "abilities/animation_gate.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::abilities {

/// One tick of a drain: 0.25 s, retail's measured step and the design's
/// `tick_timer`.
inline constexpr auto kDrainTick = std::chrono::milliseconds(250);

/// A held ability whose cost is being charged on the clock.
struct HeldDrain {
    uint64_t ability_id = 0;
    /// The client's `ClientInstanceId` for the use that started it. The
    /// release names the use by it, and so does retail's own
    /// `ServerNotifyHeldAbilityCancelled_Implementation`, which matches the
    /// active ability on it (`cmp [r13+0x64], r8d`,
    /// docs/open-question-hold-ability-release.md).
    int32_t instance = 0;
    AnimationClock::time_point started{};
    AnimationClock::time_point next_tick{};
    /// What it has taken so far and in how many ticks, for the one line
    /// that says so when it ends.
    double spent = 0;
    uint32_t charged = 0;
    /// Whether the log has already said that a tick could not be paid, or
    /// could not be priced. Once per drain: at four ticks a second, a line
    /// per tick is the log a drain cannot afford.
    bool short_said = false;
    bool unpriced_said = false;
};

/// Every drain one character is running, by ability.
class HeldDrains {
public:
    /// Starts the drain of this ability, and hands back the one it replaced.
    ///
    /// A fresh use of an ability that is already draining is a new press,
    /// not a repeat -- the repeats never get this far (`renews_hold`) -- so
    /// the old drain is over and the new one starts its own clock.
    std::optional<HeldDrain> start(uint64_t ability_id, int32_t instance, AnimationClock::time_point now);

    /// The abilities whose tick falls due at `now`, each clock moved on by
    /// one tick.
    ///
    /// One tick per call, never a backlog. The clock steps by `kDrainTick`
    /// from where it was due rather than from when it was noticed, so a
    /// 16 ms loop that comes round a few milliseconds late does not drift
    /// the cadence off 0.25 s; but a clock that has fallen a whole tick
    /// behind -- a stalled loop, a debugger -- starts again from now. A
    /// three-second stall is one charge and then the ordinary cadence, not
    /// twelve charges at once: nobody was sprinting through the stall that
    /// the server could see.
    std::vector<uint64_t> due(AnimationClock::time_point now);

    /// The drain the release names, taken out; nothing when no drain is
    /// that use. A release that names another use -- a Lightning Strike let
    /// go while Sprint is held -- leaves the drain running.
    std::optional<HeldDrain> release(int32_t instance);

    /// This ability's drain, taken out, whatever ended it.
    std::optional<HeldDrain> stop(uint64_t ability_id);

    HeldDrain* find(uint64_t ability_id) {
        const auto it = running_.find(ability_id);
        return it == running_.end() ? nullptr : &it->second;
    }
    const HeldDrain* find(uint64_t ability_id) const {
        const auto it = running_.find(ability_id);
        return it == running_.end() ? nullptr : &it->second;
    }
    /// The abilities being drained, in key order: what a caller ending
    /// every drain at once walks (`GameServer::end_drains`).
    std::vector<uint64_t> running() const;
    void clear() { running_.clear(); }
    bool empty() const { return running_.empty(); }
    size_t size() const { return running_.size(); }

private:
    std::map<uint64_t, HeldDrain> running_;
};

/// What a release does: the drain whose use it names, taken out, and the
/// hold that use started let go of with it (`let_go`, animation_gate.h).
///
/// The two go together or the next press is lost. The drain ends on the
/// instance; the hold, left alone, would stand until its own span ran out,
/// and a press of the same ability inside that span is read as the key
/// still being down -- the trigger returns before the use is confirmed and
/// before a drain can start, so a Sprint pressed again within half a second
/// of the last press would have run its whole second hold uncharged, and a
/// Guard pressed again within a second and a half would never have held
/// Stamina's regeneration off.
///
/// A release that ends no drain leaves the hold as it was. For every other
/// held ability the hold is also what keeps its entry in the active array
/// while the montage plays on past the release -- `Mage_LightningStrike`'s
/// strike lands 0.06 s into `CastComplete`, after the key is up -- and a
/// hold let go at the release would have the next trigger take that entry
/// out mid-strike. Nothing has measured what that does to the strike, so
/// it is not done.
std::optional<HeldDrain> release_held(HeldDrains& drains, HeldAbility& holding, int32_t instance,
                                             AnimationClock::time_point now);

// ---- Moving, for `IsMoving` ------------------------------------------------

/// How far a position has to go from the last one the client sent to be a
/// move, in centimetres -- chosen, not measured, so that rounding in a
/// standing character's moves does not read as a step.
inline constexpr double kMovedCm = 1.0;

/// How long after its last move a character still counts as moving: a
/// second. The client reports its moves in batches rather than every frame,
/// and sends none while it stands, so a short window read a sprint as
/// standing still between two batches and Sprint never paid: 400 ms already
/// did (playtest 565487b2, reported live 2026-09-21), and develop's one tick
/// (250 ms, `kDrainTick`) was never tried in front of a client (1bcae944).
/// A second is the window playtest verified in game. It bridges the gaps
/// between a running character's batches; it does not decide when a sprint
/// stops, which is the move where the player lets go (`net::player_moving`,
/// `MoveStream::wants_move`, #1620).
/// Merge of develop, 2026-09-27.
inline constexpr auto kMovingWindow = std::chrono::milliseconds(1000);

/// Whether the position went somewhere between two moves: further than
/// `kMovedCm`, on the three axes of `net::CharacterPosition`.
bool moved(const std::array<double, 3>& from, const std::array<double, 3>& to);

/// `IsMoving` for a character whose last move was at `last_moved_at`. One
/// that has not moved since it logged in is standing.
inline bool moving(AnimationClock::time_point last_moved_at, AnimationClock::time_point now) {
    return last_moved_at.time_since_epoch().count() != 0 && now - last_moved_at < kMovingWindow;
}

/// A move the client sent, taken as where the character now is: `at`
/// follows it, and `last_moved_at` becomes `now` when it went somewhere
/// from where `at` was (`moved`). The first position of a login is where
/// the character is, not a move. The character's own moves come through
/// here, and so do those of a mount it rides, which carries it along
/// (`ClientState::position_current`, docs/mounts.md).
inline void follow_move(std::optional<std::array<double, 3>>& at, AnimationClock::time_point& last_moved_at,
                        const std::array<double, 3>& to, AnimationClock::time_point now) {
    if (at && moved(*at, to)) last_moved_at = now;
    at = to;
}

// ---- Stamina's regeneration ------------------------------------------------

/// `General_Stamina_DisableRegen` lasts "1" (design/effect-records.json:14325).
inline constexpr auto kStaminaRegenPause = std::chrono::seconds(1);

/// When Stamina may regenerate again, as the drains decide it.
///
/// The design's `StaminaRegeneration` is `SelectFloat(disableRegen, 0.0,
/// 5.0)`, and `disableRegen` holds while `General_Guard` stands, while
/// `General_Sprint` stands and its source moves, and while the one-second
/// `General_Stamina_DisableRegen` does -- put on by both end hits and by
/// Sprint's stop-moving tick (design/stat-definitions.json:32141;
/// design/effect-records.json:14325, :53844, :53853). The server's sheet
/// cannot evaluate that -- it answers `IsMoving` with 0 and counts no
/// effects -- so the drain says it instead. A tick whose cost entry applied
/// (`DrainTick::engaged`: always for Guard, only while moving for Sprint)
/// holds regeneration off for a second from that tick, which is also the
/// stop-moving second after the last such tick; the end of a drain holds it
/// off for a second from the end.
struct StaminaRegenBlock {
    AnimationClock::time_point until{};

    /// Held off until at least `when`; never pulled in.
    void hold(AnimationClock::time_point when) {
        if (when > until) until = when;
    }
    /// A drain's tick. One that did not engage -- Sprint held standing
    /// still -- leaves the block where it was.
    void tick(bool engaged, AnimationClock::time_point now) {
        if (engaged) hold(now + kStaminaRegenPause);
    }
    /// A drain's end: the end hit's second.
    void ended(AnimationClock::time_point now) { hold(now + kStaminaRegenPause); }
    /// Whether Stamina may regenerate at `now`.
    bool open(AnimationClock::time_point now) const { return now >= until; }
};

/// How one hold's repeated triggers named their use: the same instance as
/// the press, or another.
///
/// A diagnostic, and nothing reads it but the log. Whether a hold may be
/// matched on its instance -- which is what would stop a refused press
/// swallowing the next one (docs/open-defects.md) -- depends on what a
/// repeat carries, and that has never been logged: the 2026-09-14 session
/// measured repeats every 31 ms without their instances, and the one of
/// 2026-09-22 had no repeats at all. The server keeps a tally per hold and
/// says it once, when the hold ends, so the next session that repeats
/// answers the question without a line per repeat.
struct HoldRepeats {
    uint64_t ability_id = 0;
    int32_t instance = 0;       // the press's
    uint32_t same = 0;          // repeats naming the press's instance
    uint32_t other = 0;         // repeats naming any other
    int32_t last_other = 0;     // the last of those, for the log

    /// A fresh press of a held ability: hands back the tally of the hold
    /// before it and starts this one's.
    HoldRepeats pressed(uint64_t ability, int32_t press_instance) {
        return std::exchange(*this, HoldRepeats{ability, press_instance});
    }
    /// A repeat of the hold. One of another ability is not this hold's.
    void repeated(uint64_t ability, int32_t repeat_instance);
    /// The hold is over: its tally, and nothing left behind.
    HoldRepeats ended() { return std::exchange(*this, HoldRepeats{}); }
    /// Whether there is anything to say: a hold that repeated at all.
    bool repeated_at_all() const { return ability_id && (same || other); }
};

}  // namespace aoc::abilities
