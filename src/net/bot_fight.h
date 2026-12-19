#pragma once
// A player bot that fights a creature on its own: `!bot fight`.
//
// Until now a bot pressed what a test told it to, one `!cast` at a time.
// A fight is the first thing it does by itself: every upkeep pass (200 ms)
// it looks at what it can sense -- its own state, where the target stands,
// whether it lives -- and takes one step: walk into reach, press the next
// ability of its rotation that is ready, wait, or end. Every press is a
// `!cast <ability> <target>` line, so it goes through the same use path a
// key press does (net/cast_command.h) and is refused for the same reasons.
//
// `fight_step` is the whole decision and touches nothing but its
// arguments, so it is tested alone (test_bot_fight); `TestPlayer`
// (net/test_player.h) senses, calls it and carries the action out.
#include "stats/stat_sheet.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// What a bot can tell about itself and its target right now.
struct BotSense {
    double x = 0, y = 0, z = 0;
    bool dead = false;
    bool casting = false;                 // a use of its own is still playing
    double self_hp_pct = 100;             // its own HP, 0-100; heal entries in the rotation gate on this
    std::vector<std::string> not_ready;   // abilities with no charge left and a cooldown running
    struct Target {
        std::string name;                 // its placement id, "gm-3"
        bool alive = true;
        bool untouchable = false;
        double x = 0, y = 0, z = 0;
        double distance_cm = 0;           // on the ground, height ignored
        double hp_pct = 100;              // 0-100
    };
    std::optional<Target> target;         // nothing: no such creature (any more)
};

/// One entry of a rotation. A plain ability name (`RotationAbility("Mage_Fireball")`) is pressed on the
/// enemy whenever its turn comes and it is ready; a heal entry is skipped unless the bot's own HP (the only
/// HP this layer senses) is below `heal_below_pct`, and is pressed on
/// `self` rather than the locked target.
struct RotationAbility {
    std::string name;
    bool is_heal = false;
    double heal_below_pct = 100;

    RotationAbility(std::string ability_name) : name(std::move(ability_name)) {}
    RotationAbility(const char* ability_name) : name(ability_name) {}
    RotationAbility(std::string ability_name, double below_pct)
        : name(std::move(ability_name)), is_heal(true), heal_below_pct(below_pct) {}
};

struct BotFight {
    /// How fast a bot walks when none is given. A tool setting, not a game number: the NPC default
    /// (`MonsterDefinition::run_speed_or_default`), since nothing in the server states a player's run speed.
    static constexpr double kDefaultSpeedCmS = 600.0;
    /// No two presses nearer than this, and the same ability not again within `kSameAbilityGapS`: a press the
    /// use path refuses (out of reach, no resource) is then tried again a second later, not five times a second.
    static constexpr double kPressGapS = 0.4;
    static constexpr double kSameAbilityGapS = 1.0;

    std::string target;                   // as asked: "nearest" or a creature's name
    std::string locked;                   // the creature it settled on; the fight never changes target
    std::vector<RotationAbility> rotation; // abilities in priority order, as `!cast` names them
    std::string basic_attack;             // pressed on the target when nothing in `rotation` is ready; empty: none
    double reach_cm = 0;                  // walk until this near; 0: stand where it is
    double speed_cm_s = kDefaultSpeedCmS;
    double limit_s = 120;                 // a fight still going after this ends "timeout"

    double elapsed_s = 0;
    int presses = 0;
    size_t next = 0;                      // where in the rotation the next look starts
    double last_press_s = -1e9;
    std::map<std::string, double> pressed_at;   // ability -> `elapsed_s` at its last press
};

struct BotFightAction {
    enum class Kind { Wait, Walk, Press, End };
    Kind kind = Kind::Wait;
    std::string ability, target;          // Press
    double x = 0, y = 0, step_cm = 0;     // Walk: toward (x, y), at most this far
    std::string reason;                   // End: target_dead, bot_dead, bot_gone, no_target, target_gone,
                                          // target_untouchable, timeout
};

/// The word to sense the target by: the creature the fight settled on, or what was asked until it has.
inline const std::string& fight_target_word(const BotFight& fight) { return fight.locked.empty() ? fight.target : fight.locked; }

/// One pass of a fight, `dt_s` after the last.
inline BotFightAction fight_step(BotFight& fight, const std::optional<BotSense>& sense, double dt_s) {
    using Kind = BotFightAction::Kind;
    const auto end = [](const char* reason) {
        BotFightAction out;
        out.kind = Kind::End;
        out.reason = reason;
        return out;
    };
    fight.elapsed_s += dt_s;
    if (!sense) return end("bot_gone");
    if (sense->dead) return end("bot_dead");
    if (!sense->target) return end(fight.locked.empty() ? "no_target" : "target_gone");
    const auto& target = *sense->target;
    if (fight.locked.empty()) fight.locked = target.name;
    if (target.untouchable) return end("target_untouchable");
    if (!target.alive) return end("target_dead");
    if (fight.elapsed_s > fight.limit_s) return end("timeout");

    if (fight.reach_cm > 0 && target.distance_cm > fight.reach_cm) {
        BotFightAction out;
        out.kind = Kind::Walk;
        out.x = target.x;
        out.y = target.y;
        // Stops a little inside its reach, so a target that shuffles does not put it straight back out.
        out.step_cm = std::min(fight.speed_cm_s * dt_s, target.distance_cm - fight.reach_cm * 0.8);
        return out;
    }
    if (sense->casting) return {};
    if (fight.elapsed_s - fight.last_press_s < BotFight::kPressGapS) return {};
    const auto ready = [&](const std::string& ability) {
        if (std::any_of(sense->not_ready.begin(), sense->not_ready.end(),
                        [&](const std::string& one) { return stats::ci_equals(one, ability); }))
            return false;
        const auto it = fight.pressed_at.find(ability);
        return it == fight.pressed_at.end() || fight.elapsed_s - it->second >= BotFight::kSameAbilityGapS;
    };
    const auto press = [&](const std::string& ability, const std::string& press_target) {
        fight.pressed_at[ability] = fight.elapsed_s;
        fight.last_press_s = fight.elapsed_s;
        ++fight.presses;
        BotFightAction out;
        out.kind = Kind::Press;
        out.ability = ability;
        out.target = press_target;
        return out;
    };
    for (size_t i = 0; i < fight.rotation.size(); ++i) {
        const size_t index = (fight.next + i) % fight.rotation.size();
        const auto& entry = fight.rotation[index];
        if (entry.is_heal && sense->self_hp_pct >= entry.heal_below_pct) continue;    // no one to heal yet
        if (!ready(entry.name)) continue;
        fight.next = (index + 1) % fight.rotation.size();
        return press(entry.name, entry.is_heal ? "self" : fight.locked);
    }
    // Nothing in the rotation was due (all on cooldown, or heals not needed): keep pressure on with the
    // basic attack rather than standing idle between skills.
    if (!fight.basic_attack.empty() && ready(fight.basic_attack)) return press(fight.basic_attack, fight.locked);
    return {};
}

}  // namespace aoc::net