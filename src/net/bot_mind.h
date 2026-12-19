#pragma once
// A player bot's own mind: what it does when no order runs. Dev instances only (net/bot_orders.h).
//
// A behaviour is the standing order -- idle, follow (alone or in a formation slot), guard a point, patrol a route --
// and the mind leaves it by itself: to fight what attacks the party (or comes near the guarded point), to flee when
// its health is low, to rest after. In a fight it presses its class's role rules (`BotRoleTable`, written from the
// design data, config/bot_roles.json): the first rule that applies, is ready and is in reach is
// pressed; nothing due, the weapon's own attack -- it never stands idle while its skills cool down. A heal is
// pressed only when someone near (itself, a party bot, a player) is below the rule's threshold.
//
// `mind_step` is the whole decision and touches nothing but its arguments, so it is tested alone (test_bot_mind);
// `BotOrders` (net/bot_orders.h) senses, calls it every `BotOrders::kThinkPeriod` and carries the action out.
#include "net/bot_fight.h"
#include "net/bot_orders.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace aoc::net {

enum class BotBehaviour { Idle, Follow, Guard, Patrol };

const char* bot_behaviour_name(BotBehaviour behaviour);
std::optional<BotBehaviour> bot_behaviour_from(const std::string& word);

/// One role rule: an ability and when to press it.
struct BotRule {
    enum class On { Enemy, Ally, Self, Taunt };
    std::string ability;
    std::string kind;                         // damage, heal, buff, taunt, cc, summon, pet: for the log
    On on = On::Enemy;                        // Taunt: an enemy that attacks someone else of the party
    double range_cm = 300;                    // farther than this, it is not pressed (a fight walks into reach)
    std::optional<double> ally_hp_below;      // Ally/Self: only for someone below this % (itself included)
    int allies_below = 1;                     // Ally: at least this many below `ally_hp_below` (a group heal)
    std::optional<double> self_hp_below;      // only while its own health is below this %
    std::optional<double> target_hp_below;    // Enemy: only on a target below this %
    std::optional<double> mana_above;         // only while its own mana is at least this %
    int enemies_near = 0;                     // Enemy: at least this many living enemies within `near_cm` of the target
    double near_cm = 800;
    std::string missing_effect;               // Self/Ally: only on one that does not carry this effect
    bool no_pet = false;                      // a summon: only with no pet out
    bool needs_pet = false;                   // a pet command: only with a pet out
    bool in_fight = true;                     // false: out of a fight too (a heal, a summon)
};

/// A class's rules for one role, in priority order, and how it stands in a fight.
struct BotRoleTable {
    std::string role;                         // tank, healer, support, damage
    std::vector<BotRule> rules;
    std::string basic;                        // the weapon's attack: pressed on the target when no rule is due
    double basic_range_cm = 300;
    double keep_cm = 250;                     // how near it stands to its target (a healer: to the one it keeps up)
    double flee_below = 25;                   // own health % under which it runs; 0: never (a tank)
};

/// data/bot_roles.json: per class its default role and a table per role it can take.
struct BotRoleBook {
    std::map<std::string, std::string> default_role;                        // class -> role
    std::map<std::string, std::vector<std::string>> setup;                  // class -> GM lines run as a new bot once
    std::map<std::string, std::map<std::string, BotRoleTable>> tables;     // class -> role -> table
    const BotRoleTable* find(const std::string& class_name, const std::string& role) const;
};

/// The book in `json` ({"classes": {"<Class>": {"role": "<default>", "roles": {"<role>": {...}}, "setup"?: [lines]}}}),
/// or why not.
std::variant<BotRoleBook, std::string> parse_bot_roles(const nlohmann::json& json);

/// What a bot's mind senses on one pass. Distances are on the ground, in cm.
struct BotMindSense {
    std::string name;                         // the bot's own name: an enemy's `on` names it when it is attacked
    BotPlace me;
    bool dead = false;
    bool casting = false;                     // a use of its own is still playing
    double hp_pct = 100, mana_pct = 100;
    std::vector<std::string> not_ready;       // abilities with no charge left and a cooldown running
    std::vector<std::string> effects;         // what stands on it
    bool pet = false;                         // a pet of its own is out
    struct Ally {
        std::string name;                     // a character's name: a player or another bot
        BotPlace at;
        double hp_pct = 100;
        bool dead = false;
        bool bot = false;
        std::string role;                     // a bot's role; empty for a player
        std::string target;                   // a bot's fight target; empty when none
        std::vector<std::string> effects;
    };
    std::vector<Ally> allies;                 // the other characters near it, never itself
    struct Enemy {
        std::string name;                     // its placement id, "gm-3"
        BotPlace at;
        double hp_pct = 100;
        bool alive = true;
        std::string on;                       // the character it is attacking now; empty: none
    };
    std::vector<Enemy> enemies;               // creatures near it that are not on its side
    std::optional<BotPlace> leader;           // the one it follows or guards, when that one is in the world
};

struct BotMind {
    enum class State { Idle, Follow, Guard, Patrol, Fight, Flee, Rest, Dead };
    /// Its next turn at thinking (BotOrders::think, util/tick_schedule.h `phased_due`).
    std::chrono::steady_clock::time_point think_due{};
    /// Back to the behaviour this long after a fight with nothing left to fight.
    static constexpr double kQuietS = 2.0;
    /// A fleeing bot runs this far from what it fled.
    static constexpr double kFleeCm = 3000.0;
    /// Rest: it stands until health and mana are both this high, or this long.
    static constexpr double kRestedPct = 95.0, kRestMostS = 30.0, kRestBelowPct = 60.0;
    /// A guard back at its post stands within this of it.
    static constexpr double kPostCm = 150.0;
    /// A patrol point is reached this near.
    static constexpr double kRouteCm = 120.0;
    /// A formation slot is kept this near; further than `BotMover::kCatchUpCm`, it is put there.
    static constexpr double kSlotCm = 80.0;
    /// An idle bot turns to the nearest player within this.
    static constexpr double kIdleLookCm = 1500.0;

    BotBehaviour behaviour = BotBehaviour::Idle;
    std::string leader;                       // follow / guard-who: a character's name
    double stop_cm = 300;                     // follow: how near it keeps
    bool assist = true;                       // follow / idle: fights what attacks the party, not only itself
    std::string formation;                    // follow as a squad: line, column, wedge, circle; empty: on his footsteps
    int slot = 1, of = 1;                     // its slot (1 = first behind the leader) of how many bots
    double spacing_cm = 250;
    std::array<double, 3> post{};             // guard: where it stands (capsule centre)
    double radius_cm = 1000;                  // guard: around the post; patrol: around itself
    std::vector<std::array<double, 3>> route; // patrol: capsule centres, walked in order
    bool loop = true;
    double pause_s = 2;
    double speed_cm_s = BotFight::kDefaultSpeedCmS;

    std::string role;                         // as the role book names it
    std::optional<BotRoleTable> table;        // nothing: no rules for its class (it never fights by itself)
    bool set_up = false;                      // its class's setup lines have run

    // Set by a `fight` order: the target it keeps until that one dies or is gone (`ordered_end` then says which).
    bool ordered = false;
    std::string ordered_end;

    State state = State::Idle;
    std::string engaged;                      // the enemy it fights now
    double elapsed_s = 0, quiet_s = 0, rest_s = 0, paused_s = 0;
    size_t route_at = 0;
    double last_press_s = -1e9;
    std::map<std::string, double> pressed_at;
    std::array<double, 2> flee_to{};
    BotMover follow;                          // follow on the leader's footsteps
    std::optional<BotPlace> leader_seen;      // formation: the leader at the last look
    double leader_heading_deg = 0;            // formation: the way he walked last
};

const char* bot_mind_state_name(BotMind::State state);

struct BotMindAction {
    enum class Kind { Wait, Walk, Face, Teleport, Press };
    Kind kind = Kind::Wait;
    double x = 0, y = 0, z = 0;               // Walk: walk toward here (stopping `stop_cm` short); Teleport: put here
    double stop_cm = 0;
    double speed_cm_s = 0;                    // Walk
    double yaw = 0;                           // Face, Teleport
    std::string ability, target;              // Press: `target` is self, a creature (gm-3) or a character's name
    std::string why;                          // Press: the rule and what made it apply, for the log
};

/// Where slot `slot` (1..of) of a formation stands from its leader, world cm (dx, dy), the leader walking toward
/// `heading_deg`.
std::array<double, 2> bot_formation_offset(const std::string& formation, int slot, int of, double spacing_cm,
                                           double heading_deg);

/// One pass of a bot's mind, `dt_s` after the last.
BotMindAction mind_step(BotMind& mind, const BotMindSense& sense, double dt_s);

}  // namespace aoc::net
