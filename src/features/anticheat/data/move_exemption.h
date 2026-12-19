#pragma once
// Which of a character's moves the movement judge (move_judge.h) takes as a new place instead of judging, and how much of that a
// character can have. Pure: the server reads the character, the catalog and the clocks and hands plain facts in; a test drives it
// without a server. Where it is applied: GameServer::move_terms (game_server_inbound.cpp).
#include <cstdint>
#include <string_view>

#include "features/anticheat/data/move_judge.h"

namespace aoc::anticheat {

/// Whether an ability whose design record names MoveSpeedMult as its speed source (`speed_source` "move") moves THIS character's own pawn,
/// so that its window may exempt the character's moves: a mount ability while the character rides (`class_name` "MountAbility" in
/// design/ability-definitions.json), or an ability of the character's own class that is not its pet's (Summoner_Pet_Hunter_Lunge is the
/// pet's lunge: it carries the Summoner's class name, takes the player's trigger slot, has a 0.1 s cooldown and moves nothing of the
/// player). A creature's ability (Goblin_Elude, Raven_Glide, Raven_Retreat) is no character's.
inline bool ability_moves_own_pawn(std::string_view ability_class, std::string_view ability_name, std::string_view character_class,
                                   bool mounted) {
    if (ability_class == "MountAbility") return mounted;
    if (ability_name.find("_Pet_") != std::string_view::npos) return false;
    return !character_class.empty() && ability_class == character_class;
}

/// Whether a move `since_trigger_s` after the trigger of a movement ability is inside its window: to the later of the hold's end (`max_hold_seconds`,
/// 0 for an ability that is not held) and the animation's end. The server's own end of a released hold (`take_hold_end`) is not in it: Tank_Charge
/// tapped is ended at the key's release, and the client charges on to AoCAnimEnd 1.8255 s (design/ability-gates.json:151662).
inline bool ability_window_open(double since_trigger_s, double max_hold_s, double animation_s) {
    return since_trigger_s >= 0 && since_trigger_s < (max_hold_s > animation_s ? max_hold_s : animation_s);
}

/// How much of a connection's moves may be exempt on an ability's account (OURS): at most kPerPeriodS of every kPeriodS seconds. Honest use
/// is one window per cooldown (Tank_Charge 30 s, Ranger_Disengage and Bard_Misc_Flourish 20 s, a mount's charge 20 s and sprint 30 s;
/// design/ability-definitions.json) of 1-2 s, so this holds a re-trigger that comes sooner (an ability with a short or no cooldown, or one the
/// server admits more often than its cooldown) to its share of the time, and the exemption cannot be held open by pressing it again.
class ExemptBudget {
public:
    static constexpr double kPeriodS = 10.0;
    static constexpr double kPerPeriodS = 4.0;

    /// A move at `wall_s` that an ability's window would exempt: true while this connection still has exemption to spend. The move is charged
    /// the time since the previous one asked (a gap over a second is a new window and costs one move's worth, 50 ms).
    bool take(double wall_s) {
        if (wall_s - period_start_ >= kPeriodS || wall_s < period_start_) {
            period_start_ = wall_s;
            used_ = 0;
        }
        const double gap = wall_s - last_;
        used_ += last_ > 0 && gap >= 0 && gap < 1.0 ? gap : 0.05;
        last_ = wall_s;
        return used_ <= kPerPeriodS;
    }

private:
    double period_start_ = 0, used_ = 0, last_ = 0;
};

/// What the character's own state says about judging its next move: `gm_free` a GM walking through the world or at a speed multiplier of its
/// own; `ability_window` that an ability moving the pawn is in flight (`ability_moves_own_pawn`, and the clock inside its window); `speed_mult`
/// the live MoveSpeedMult. A GM costs the budget nothing.
inline MoveTerms make_terms(bool gm_free, double speed_mult, bool ability_window, ExemptBudget& budget, double wall_s) {
    MoveTerms terms;
    terms.speed_scale = speed_mult;
    terms.exempt = gm_free || (ability_window && budget.take(wall_s));
    return terms;
}

}  // namespace aoc::anticheat
