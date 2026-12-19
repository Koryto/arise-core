#pragma once
// When a login's weapon passes run (docs/held-items-wire.md, "Which set is drawn at login" and "The pass after the
// hold comes at once"; docs/abilities.md, "A slow login loses both passes").
//
// The client fills the hand and the general actions bar's weapon slot only from a *change* that arrives after it
// has built the character's mesh: `OnRep_HeldItems` / `OnRep_IsUsingRangedWeapon` reach the held-set refresh
// protocol-ref, whose `SetItem` (protocol-ref) returns at once when nothing changed, and the bar's slot follows
// `OnRep_WeaponSkillLineId`. Retail sends HeldItems and the skill line once, 58 ms after the pawn's open
// (fixtures/reference trace, pkt107), and never again; this server sends them before the client has built the
// character, so it runs passes of its own:
//
//   refresh  the ability arrays cleared and written again, and the skill line (`GameServer::refresh_abilities`);
//   nudge    `bIsUsingRangedWeapon` flipped and set back, then an empty skill line and the weapon's, so both
//            RepNotifies fire (`GameServer::nudge_weapon_slot`).
//
// Two runs in a login. The first is timed from the first send of the login's abilities -- the refresh three seconds
// after it, the nudge seven after the refresh, ten in all: a fast client has built its mesh by then (4.5 to 6 s
// after the spawn on this PC, docs/held-items-wire.md).
//
// The second is timed from the end of the login hold (`EmberspringService::TeleportMoves::login_hold_over`). That
// end is the server's best sign that the client is through loading, and no proof that its character exists. A login
// hold ends (net/character/player_teleport.h) when the pawn, let fall, reports a Walking move -- it stands; when the
// fall guard's window (`kLoginFallGuard`, 8 s from the first move after the last release) or its total
// (`kLoginGuardTotal`, 30 s from the first move after the first release) runs out, whatever the pawn does; or when a
// stage is given up, the placing not taken or the release not followed in `kGiveUp` (10 s), which is `Abandoned` and
// ends the hold all the same. And the hold is let go by the server's clock, not by the mesh: `kLoginLayoutSettle`
// (10 s) after the node layouts near the player are in, at the earliest from its first move, or `kLoginHoldMax`
// (25 s). A client that is slow but not frozen can move, and so be held and let go, before its mesh exists. The one measurement of the mesh against the end of a hold is a frozen client's: the
// 2026-10-02 client built its mesh 1 s before its hold was over, because it resumed from one long frame and the hold
// let it go at once.
//
// So the run after the hold has an early pass and keeps the late one it had:
//   * the refresh with the next tick and a nudge one second after it (`kAfterHoldOver`): for a client that stands in
//     its world with an empty hand, which until R3-2 waited ten seconds for the nudge (Discord bug round 3: "if i log
//     in the game, i cant use weapons before i use q/swap", "No valid weapon available", `AbilityFailure_InvalidWeapon`;
//     the cause is a hypothesis);
//   * and a last nudge ten seconds after the end of the hold (`kLastNudgeAfterHold`), where the run after the hold had
//     its one nudge before R3-2 (three seconds to the refresh, seven to the nudge): the safety net for a client whose
//     mesh comes later than a second after the hold.
// The order refresh, then nudge is kept, and so is the first run.
//
// One run after the hold per connection: a login has one hold (it starts on the first pawn move of a character with
// no position yet). Every nudge the run after the hold had before R3-2 is still sent, and every one the first run had
// as well: the end of the hold takes the place of a first refresh that has not run yet (as it did, three seconds
// later), and takes no nudge away -- a first-run nudge still owed comes as well. On this PC the hold ends 13.6 to
// 19.4 s after `ClientRestart`, after the first run's nudge, so the two runs do not meet.
//
// And, to tell the next report apart from this one, when a login's first swap request came: after the first send,
// after the end of the hold, after the last nudge and after the client's last ability use (`take_first_swap`, logged
// by `GameServer::handle_ranged_weapon_toggle`). A swap request is not always a Q: a Bard's client asked for its ranged
// set on its own 11 ms after a Story landed (docs/open-defects.md, "The client asked for the ranged set the moment a
// Bard Story landed"), and every new Bard logs in where that was seen. A first request right after an ability use is
// likely that; one before the nudge after the hold was pressed in the window that nudge closes; one long after the
// last nudge, from a player who reports an empty hand, says the passes are not what fails.
//
// Nothing here sends anything, and the clock is the caller's. ClientState holds one per connection and resets it
// with the connection.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::net {

class LoginWeaponPasses {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = std::chrono::milliseconds;

    /// What a run of the passes is timed from.
    enum class Run : uint8_t {
        FirstSend,  ///< the first send of the login's abilities (`GameServer::send_known_abilities`)
        HoldOver,   ///< the end of the login hold (`GameServer::rearm_ability_refresh`)
    };

    /// Which nudge: the first run has one, the run after the hold two.
    enum class Nudge : uint8_t {
        TenSecondsIn,         ///< the first run's: seven seconds after its refresh, ten after the first send
        AtHoldEnd,            ///< the run after the hold's early one: a second after its refresh, at once after the hold
        TenSecondsAfterHold,  ///< and its last: ten seconds after the end of the hold, the safety net
    };
    static constexpr Run run_of(Nudge nudge) { return nudge == Nudge::TenSecondsIn ? Run::FirstSend : Run::HoldOver; }
    /// What the log says of a nudge: "[WeaponSet] <name> shown its <set> set <this>: hand and weapon slot".
    static constexpr const char* name(Nudge nudge) {
        switch (nudge) {
        case Nudge::TenSecondsIn: return "ten seconds in";
        case Nudge::AtHoldEnd: return "at the end of its login hold";
        case Nudge::TenSecondsAfterHold: return "ten seconds after its login hold";
        }
        return "";
    }

    /// A run's first two delays: from what it is timed from to the refresh, and from the refresh to its (first) nudge.
    struct Delays {
        Duration refresh;
        Duration nudge;
    };
    /// Three seconds, then seven more: the nudge "ten seconds in" (live-verified 2026-09-16 on a fast client).
    static constexpr Delays kAfterFirstSend{std::chrono::seconds(3), std::chrono::seconds(7)};
    /// At once, then one second: for a client that stands in its world with an empty hand after its loading screen.
    static constexpr Delays kAfterHoldOver{std::chrono::seconds(0), std::chrono::seconds(1)};
    /// From the end of the hold to the run after it's last nudge: the three and seven seconds that run had before R3-2.
    static constexpr Duration kLastNudgeAfterHold{std::chrono::seconds(10)};
    static constexpr Delays delays(Run run) { return run == Run::HoldOver ? kAfterHoldOver : kAfterFirstSend; }

    /// The login's abilities were first sent: the first run's refresh is owed `kAfterFirstSend.refresh` from now.
    /// It never takes the place of a refresh after the hold that is still owed.
    void first_sent(TimePoint now) {
        first_sent_at_ = now;
        if (refresh_ && refresh_->run == Run::HoldOver) return;
        refresh_ = Due{Run::FirstSend, now + kAfterFirstSend.refresh};
    }

    /// The login hold is over: the refresh is owed at once, in the place of the first run's when that has not run
    /// yet; a first-run nudge that is owed stays owed. False, and nothing armed, when this connection's hold was over
    /// before.
    bool hold_over(TimePoint now) {
        if (hold_over_at_) return false;
        hold_over_at_ = now;
        refresh_ = Due{Run::HoldOver, now + kAfterHoldOver.refresh};
        return true;
    }

    /// The refresh, when it is due: which run it belongs to, and it is no longer owed. The caller sends it and
    /// then calls `refreshed` with the run, which owes the run's nudge.
    std::optional<Run> take_refresh(TimePoint now) {
        if (!refresh_ || now < refresh_->at) return std::nullopt;
        const auto run = refresh_->run;
        refresh_.reset();
        return run;
    }

    /// The refresh of `run` went out: its first nudge is owed `delays(run).nudge` from now.
    void refreshed(Run run, TimePoint now) {
        if (run == Run::HoldOver) hold_nudge_ = NudgeDue{Nudge::AtHoldEnd, now + kAfterHoldOver.nudge};
        else first_nudge_ = NudgeDue{Nudge::TenSecondsIn, now + kAfterFirstSend.nudge};
    }

    /// The nudge, when one is due -- the earlier, when both runs owe one -- which one it is, and it is no longer
    /// owed. The run after the hold's early nudge owes its last one, `kLastNudgeAfterHold` after the end of the hold.
    std::optional<Nudge> take_nudge(TimePoint now) {
        auto* due = earliest(first_nudge_, hold_nudge_);
        if (!due || now < (*due)->at) return std::nullopt;
        const auto nudge = (*due)->nudge;
        due->reset();
        if (nudge == Nudge::AtHoldEnd && hold_over_at_)
            hold_nudge_ = NudgeDue{Nudge::TenSecondsAfterHold, *hold_over_at_ + kLastNudgeAfterHold};
        last_nudge_ = NudgeDue{nudge, now};
        return nudge;
    }

    /// When a login's first swap request came, measured from what the passes are timed from and from the client's
    /// last ability use. Each is empty when it has not happened yet.
    struct FirstSwap {
        std::optional<Duration> since_first_send;
        std::optional<Duration> since_hold_over;
        std::optional<Duration> since_nudge;
        Nudge nudge = Nudge::TenSecondsIn;  ///< the last nudge, when there was one
        std::optional<Duration> since_ability_use;
    };
    /// The first swap request of the connection, once; empty for every later one. `last_ability_use` is when the
    /// client last triggered an ability (`ClientState::last_trigger_at`); it counts only when it is this login's,
    /// at or after the first send of its abilities -- the trigger's slot outlives a new handshake on the same record.
    std::optional<FirstSwap> take_first_swap(TimePoint now, std::optional<TimePoint> last_ability_use = std::nullopt) {
        if (first_swap_taken_) return std::nullopt;
        first_swap_taken_ = true;
        FirstSwap out;
        if (first_sent_at_) out.since_first_send = since(*first_sent_at_, now);
        if (hold_over_at_) out.since_hold_over = since(*hold_over_at_, now);
        if (last_nudge_) {
            out.since_nudge = since(last_nudge_->at, now);
            out.nudge = last_nudge_->nudge;
        }
        if (last_ability_use && first_sent_at_ && *last_ability_use >= *first_sent_at_)
            out.since_ability_use = since(*last_ability_use, now);
        return out;
    }

    /// "12.3 s after its abilities were first sent, 2.1 s after its login hold was over, 1.1 s after the nudge at the
    /// end of its login hold, with no ability used this login" -- what is not known is said so. `ability` names the
    /// last ability used, when there was one.
    static std::string describe(const FirstSwap& swap, std::string_view ability = {}) {
        std::string out = seconds(swap.since_first_send, "after its abilities were first sent", "before its abilities were sent");
        out += ", " + seconds(swap.since_hold_over, "after its login hold was over", "with no login hold over yet");
        out += ", " + (swap.since_nudge ? seconds(swap.since_nudge, std::string("after the nudge ") + name(swap.nudge), "")
                                        : std::string("before any weapon nudge"));
        out += ", " + (swap.since_ability_use
                           ? seconds(swap.since_ability_use,
                                     "after its last ability use (" + std::string(ability.empty() ? "unnamed" : ability) + ")", "")
                           : std::string("with no ability used this login"));
        return out;
    }

    // For the log and the tests.
    std::optional<TimePoint> refresh_at() const { return refresh_ ? std::optional<TimePoint>(refresh_->at) : std::nullopt; }
    std::optional<Run> refresh_run() const { return refresh_ ? std::optional<Run>(refresh_->run) : std::nullopt; }
    /// The next nudge owed, of either run, and when.
    std::optional<TimePoint> nudge_at() const {
        const auto* next = earliest(first_nudge_, hold_nudge_);
        return next ? std::optional<TimePoint>((*next)->at) : std::nullopt;
    }
    std::optional<Nudge> owed_nudge() const {
        const auto* next = earliest(first_nudge_, hold_nudge_);
        return next ? std::optional<Nudge>((*next)->nudge) : std::nullopt;
    }
    bool hold_was_over() const { return hold_over_at_.has_value(); }

    /// A new connection: nothing owed, nothing seen.
    void reset() { *this = LoginWeaponPasses{}; }

private:
    struct Due {
        Run run = Run::FirstSend;
        TimePoint at{};
    };
    struct NudgeDue {
        Nudge nudge = Nudge::TenSecondsIn;
        TimePoint at{};
    };

    // The earlier of two owed nudges, nullptr when neither is.
    template <typename Slot>
    static Slot* earliest(Slot& a, Slot& b) {
        if (!a) return b ? &b : nullptr;
        if (!b) return &a;
        return b->at < a->at ? &b : &a;
    }

    static Duration since(TimePoint then, TimePoint now) {
        return now < then ? Duration::zero() : std::chrono::duration_cast<Duration>(now - then);
    }

    static std::string seconds(const std::optional<Duration>& duration, const std::string& known, const char* unknown) {
        if (!duration) return unknown;
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.1f s ", static_cast<double>(duration->count()) / 1000.0);
        return buffer + known;
    }

    std::optional<Due> refresh_;
    std::optional<NudgeDue> first_nudge_;  ///< the first run's
    std::optional<NudgeDue> hold_nudge_;   ///< the run after the hold's, early and then last
    std::optional<TimePoint> first_sent_at_;
    std::optional<TimePoint> hold_over_at_;
    std::optional<NudgeDue> last_nudge_;
    bool first_swap_taken_ = false;
};

}  // namespace aoc::net
