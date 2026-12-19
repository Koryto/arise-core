#pragma once
// A creature's look before its fight (#1829): the part of its StateTree between being aggroed and fighting, which
// design/creature-ai-records.json writes as a plan's `alerted` (design generator, W34). The bear
// (ST_Bear Aggroed/Alerted) rears up at a player it noticed more than 14 m off, waits, creeps closer at half speed,
// and looks again; the spider (ST_Spider Aggroed/Enter Combat/Alerted) faces them, backs off when they are behind it
// and circles them 14 m out, until they come within 8 m, hurt it, or 14 s pass. docs/creature-ai.md, "The alert".
//
// A small runner of that part of the tree, as the StateTree runs it where this server can say (SEEN: the transitions,
// their conditions and the tasks are the export's; the three Blueprint conditions' tests are their bytecode's). Its
// INFERRED rules, each said where it is used: transitions are taken by priority, then from the leaf up; a leaf's state
// completes when one of its own tasks that can finish does (a parent's tasks run, but do not end it); a completion no
// transition takes reselects the alert's top; a transition into a state already active keeps that state's clock (the
// spider's Alerted task does not change on reselect) and re-enters the states under it.
//
// Pure: `test_npc_alert` runs the bear's and the spider's programs with no server.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

/// One condition of the alert, or an all/any of them.
struct NpcAlertTest {
    enum class Kind : uint8_t {
        True, False,
        HealthBelow,      // GetHealthPercent()/100 < value (STC_HealthPercentage_C bytecode; the native check read alike)
        WithinCentre,     // centre to centre < value (STC_Distance_C bytecode: VSize(Agent - Target) < Distance)
        WithinEdge,       // edge to edge < value (AoCSTC_DistanceCheck, as the plan's gates read it)
        Angle,            // the target within value degrees of its facing
        Cooldown,         // `identifier` not cooling down
        Random,           // a roll under value
        ElapsedAtLeast,   // `state`'s clock at least value seconds (a Float Compare on its TaskElapsedTime)
        Dead,             // `of_target` dead (or, `inverse`, alive)
        NoTarget,
        All, Any,
    };
    Kind kind = Kind::True;
    bool of_target = false;
    bool inverse = false;
    double value = 0;
    int sense = 0;              // Within*: 1 the hearing radius, 2 the sight radius instead of `value`
    size_t state = 0;
    std::string identifier;
    std::vector<NpcAlertTest> of;
};

struct NpcAlertTask {
    enum class Kind : uint8_t { Wait, Rotate, UseAbility, Arm, MoveToTarget, Backpedal, Orbit, Stop, ClearThreat,
                                IdleReset, BehaviourState, Quiet };
    Kind kind = Kind::Quiet;
    double s = -1;               // Wait/Rotate/Orbit: its time; < 0 none
    double spread_s = 0;         // Wait's RandomDeviation
    bool forever = false;        // Wait's bRunForever
    double deg_s = 360;          // Rotate
    double speed = 1;            // MoveToTarget/Backpedal/Orbit: x its run speed
    double cm = 0;               // MoveToTarget arrival, Backpedal until, Orbit radius
    double tolerance_cm = 0;     // Orbit
    double adjust_deg = 0;       // Orbit
    std::optional<bool> clockwise;   // Orbit; none: rolled each time it is entered
    std::string ability;         // UseAbility
    uint64_t ability_id = 0;
    bool stop_movement = false;
    std::string behaviour;       // BehaviourState
    std::string arms;            // a cooldown armed when its state completes
    double arms_s = 0;
    bool completes = true;       // false: OverrideStatus/CanSucceed say it never ends itself
};

enum class NpcAlertExit : uint8_t { None, Combat, Idle, Leash, Dead };

struct NpcAlertTransition {
    enum class Trigger : uint8_t { Tick, Completed, Succeeded, Failed };
    Trigger trigger = Trigger::Tick;
    int priority = 0;            // None 0 .. Critical 5
    NpcAlertTest when;
    std::optional<size_t> to;
    NpcAlertExit exit = NpcAlertExit::None;
};

struct NpcAlertState {
    std::string name;
    std::optional<size_t> parent;
    std::vector<size_t> children;
    NpcAlertTest enter;
    std::vector<NpcAlertTask> tasks;
    std::vector<NpcAlertTransition> transitions;
};

struct NpcAlertProgram {
    std::string state;           // its path in the tree, "Root/Aggroed/Alerted"
    std::vector<NpcAlertState> states;   // 0 is the top
    bool runnable = false;
    std::vector<std::string> why;
};

/// What the server knows of the creature and its target this tick.
struct NpcAlertView {
    double now_s = 0;
    double health_fraction = 1, target_health_fraction = 1;
    bool target_valid = true, target_dead = false;
    double centre_cm = 0, edge_cm = 0, angle_off_deg = 0;
    double hearing_cm = 0, sight_cm = 0;
    std::function<bool(const std::string&)> cooling;   // identifier -> cooling down
    std::function<double()> roll;                      // [0, 1)
    enum class Ability : uint8_t { None, Succeeded, Failed };
    Ability ability = Ability::None;                   // how the ability this run threw ended, the tick it ended
};

/// What the server is to do this tick.
struct NpcAlertOrders {
    NpcAlertExit exit = NpcAlertExit::None;
    std::optional<double> face_deg_s;
    const NpcAlertTask* throw_ability = nullptr;        // throw this now; tell the run how it ended
    enum class Move : uint8_t { None, Stop, ToTarget, Backpedal, Orbit };
    Move move = Move::None;
    const NpcAlertTask* moving = nullptr;               // the task that moves it, for its numbers
    bool clockwise = true;
    std::vector<std::pair<std::string, double>> arm;   // cooldowns armed: identifier, seconds
    bool clear_threat = false;
    std::vector<std::string> entered;                   // the states entered, for the log
    std::optional<std::string> behaviour;               // a behaviour state set on entry
};

inline bool npc_alert_holds(const NpcAlertTest& test, const NpcAlertView& view, const std::vector<double>& clocks) {
    using K = NpcAlertTest::Kind;
    const auto limit = [&] { return test.sense == 1 ? view.hearing_cm : test.sense == 2 ? view.sight_cm : test.value; };
    bool out = true;
    switch (test.kind) {
    case K::True: out = true; break;
    case K::False: out = false; break;
    case K::HealthBelow:
        out = (test.of_target ? view.target_health_fraction : view.health_fraction) < test.value;
        break;
    case K::WithinCentre: out = view.target_valid && view.centre_cm < limit(); break;
    case K::WithinEdge: out = view.target_valid && view.edge_cm < limit(); break;
    case K::Angle: out = view.target_valid && view.angle_off_deg < test.value; break;
    case K::Cooldown: out = !(view.cooling && view.cooling(test.identifier)); break;
    case K::Random: out = (view.roll ? view.roll() : 0.0) < test.value; break;
    case K::ElapsedAtLeast:
        out = test.state < clocks.size() && clocks[test.state] >= 0 && view.now_s - clocks[test.state] >= test.value;
        break;
    case K::Dead: out = test.of_target ? (!view.target_valid || view.target_dead) : false; break;
    case K::NoTarget: out = !view.target_valid; break;
    case K::All:
        out = std::all_of(test.of.begin(), test.of.end(), [&](const auto& one) { return npc_alert_holds(one, view, clocks); });
        break;
    case K::Any:
        out = std::any_of(test.of.begin(), test.of.end(), [&](const auto& one) { return npc_alert_holds(one, view, clocks); });
        break;
    }
    return out != test.inverse;
}

/// One creature's run of its alert, kept on its fight (`NpcFight::alert`).
class NpcAlertRun {
public:
    NpcAlertOrders tick(const NpcAlertProgram& program, const NpcAlertView& given) {
        NpcAlertOrders orders;
        // The cooldowns it armed itself count at once, before the server has stored them.
        NpcAlertView view = given;
        view.cooling = [this, &given](const std::string& id) {
            const auto armed = armed_.find(id);
            return (given.cooling && given.cooling(id)) || (armed != armed_.end() && given.now_s < armed->second);
        };
        if (program.states.empty()) {
            orders.exit = NpcAlertExit::Combat;
            return orders;
        }
        if (clocks_.size() != program.states.size()) clocks_.assign(program.states.size(), -1.0);
        if (active_.empty() && !select_from(program, 0, view, orders)) {
            orders.exit = NpcAlertExit::Combat;   // nothing under its top can be entered: as if it had none
            return orders;
        }
        // How its ability ended, if it threw one.
        if (view.ability == NpcAlertView::Ability::Succeeded) ability_ = Status::Succeeded;
        if (view.ability == NpcAlertView::Ability::Failed || throw_failed) ability_ = Status::Failed;
        throw_failed = false;
        const auto leaf_status = status(program, view);
        // Transitions: the highest priority first, then from the leaf up, then as written (INFERRED).
        const NpcAlertTransition* taken = nullptr;
        for (int priority = 5; priority >= 0 && !taken; --priority)
            for (auto it = active_.rbegin(); it != active_.rend() && !taken; ++it)
                for (const auto& transition : program.states[*it].transitions) {
                    if (transition.priority != priority || !fires(transition.trigger, leaf_status)) continue;
                    if (!npc_alert_holds(transition.when, view, clocks_)) continue;
                    taken = &transition;
                    break;
                }
        if (leaf_status == Status::Succeeded)
            for (const auto& task : program.states[active_.back()].tasks)
                if (!task.arms.empty()) {
                    orders.arm.emplace_back(task.arms, task.arms_s);
                    armed_[task.arms] = view.now_s + task.arms_s;
                }
        if (taken) {
            if (taken->exit != NpcAlertExit::None) {
                orders.exit = taken->exit;
                orders.throw_ability = nullptr;
                return orders;
            }
            if (taken->to && !enter(program, *taken->to, view, orders)) {
                orders.exit = NpcAlertExit::Combat;
                return orders;
            }
        } else if (leaf_status != Status::Running) {
            // A completion no transition takes: its top again (INFERRED).
            if (!enter(program, 0, view, orders)) {
                orders.exit = NpcAlertExit::Combat;
                return orders;
            }
        }
        // What the active states' tasks do, the top first, so a leaf's movement wins.
        for (const auto index : active_)
            for (const auto& task : program.states[index].tasks) run(task, view, orders);
        return orders;
    }

    /// The active states, top first (for the log and the tests).
    const std::vector<size_t>& active() const { return active_; }
    /// When the server last set a walk going for it, kept here between ticks.
    double walk_at_s = -1;
    /// Set by the server when the ability `tick` told it to throw could not be: the leaf fails on the next tick.
    bool throw_failed = false;

private:
    enum class Status : uint8_t { Running, Succeeded, Failed };

    static bool fires(NpcAlertTransition::Trigger trigger, Status leaf) {
        switch (trigger) {
        case NpcAlertTransition::Trigger::Tick: return true;
        case NpcAlertTransition::Trigger::Completed: return leaf != Status::Running;
        case NpcAlertTransition::Trigger::Succeeded: return leaf == Status::Succeeded;
        case NpcAlertTransition::Trigger::Failed: return leaf == Status::Failed;
        }
        return false;
    }

    // The leaf's status: Succeeded when one of its own tasks that can finish has (INFERRED: a state of several
    // tasks ends with the first, as the bear's creep ends at its 2 s wait); Failed when its ability could not be
    // thrown or was cut.
    Status status(const NpcAlertProgram& program, const NpcAlertView& view) const {
        const auto& leaf = program.states[active_.back()];
        const double elapsed = view.now_s - leaf_entered_;
        for (const auto& task : leaf.tasks) {
            if (!task.completes) continue;
            using K = NpcAlertTask::Kind;
            switch (task.kind) {
            case K::Wait:
                if (!task.forever && elapsed >= std::max(0.0, task.s + spread_)) return Status::Succeeded;
                break;
            case K::Rotate:
            case K::Orbit:
                if (task.s > 0 && elapsed >= task.s) return Status::Succeeded;
                break;
            case K::UseAbility:
                if (ability_ == Status::Failed) return Status::Failed;
                if (ability_ == Status::Succeeded) return Status::Succeeded;
                break;
            case K::MoveToTarget:
                if (view.target_valid && view.edge_cm <= task.cm) return Status::Succeeded;
                break;
            case K::Backpedal:
                if (!view.target_valid || view.centre_cm >= task.cm) return Status::Succeeded;
                break;
            case K::ClearThreat:
            case K::IdleReset: return Status::Succeeded;
            default: break;
            }
        }
        return Status::Running;
    }

    // Enter `index`: the states above it stay (and keep their clocks), it and the ones under it are entered, its
    // children chosen in order by their enter conditions down to a leaf. False when no leaf can be reached.
    bool enter(const NpcAlertProgram& program, size_t index, const NpcAlertView& view, NpcAlertOrders& orders) {
        std::vector<size_t> path;
        for (std::optional<size_t> at = index; at; at = program.states[*at].parent) path.insert(path.begin(), *at);
        std::vector<size_t> kept;
        for (const auto one : path)
            if (std::find(active_.begin(), active_.end(), one) != active_.end()) kept.push_back(one);
            else break;
        active_ = path;
        for (size_t i = kept.size(); i < path.size(); ++i) entered(program, path[i], view, orders);
        // A transition into an active state reselects under it: its children are entered afresh.
        return descend(program, view, orders);
    }

    bool select_from(const NpcAlertProgram& program, size_t index, const NpcAlertView& view, NpcAlertOrders& orders) {
        active_ = {index};
        entered(program, index, view, orders);
        return descend(program, view, orders);
    }

    bool descend(const NpcAlertProgram& program, const NpcAlertView& view, NpcAlertOrders& orders) {
        while (!program.states[active_.back()].children.empty()) {
            const auto& children = program.states[active_.back()].children;
            const auto next = std::find_if(children.begin(), children.end(), [&](size_t child) {
                return npc_alert_holds(program.states[child].enter, view, clocks_);
            });
            if (next == children.end()) return false;
            active_.push_back(*next);
            entered(program, *next, view, orders);
        }
        leaf_entered_ = view.now_s;
        ability_ = Status::Running;
        thrown_ = false;
        orders.throw_ability = nullptr;   // a leaf passed through this tick throws nothing
        spread_ = 0;
        const auto& leaf = program.states[active_.back()];
        for (const auto& task : leaf.tasks) {
            if (task.kind == NpcAlertTask::Kind::Wait && task.spread_s > 0 && view.roll)
                spread_ = (view.roll() * 2.0 - 1.0) * task.spread_s;
            if (task.kind == NpcAlertTask::Kind::Orbit)
                clockwise_ = task.clockwise ? *task.clockwise : (view.roll ? view.roll() < 0.5 : true);
            if (task.kind == NpcAlertTask::Kind::UseAbility && !thrown_) {
                orders.throw_ability = &task;
                thrown_ = true;
            }
        }
        return true;
    }

    void entered(const NpcAlertProgram& program, size_t index, const NpcAlertView& view, NpcAlertOrders& orders) {
        clocks_[index] = view.now_s;
        const auto& state = program.states[index];
        orders.entered.push_back(state.name);
        for (const auto& task : state.tasks) {
            if (task.kind == NpcAlertTask::Kind::BehaviourState) orders.behaviour = task.behaviour;
            if (task.kind == NpcAlertTask::Kind::ClearThreat) orders.clear_threat = true;
        }
    }

    void run(const NpcAlertTask& task, const NpcAlertView&, NpcAlertOrders& orders) const {
        using K = NpcAlertTask::Kind;
        using M = NpcAlertOrders::Move;
        switch (task.kind) {
        case K::Rotate: orders.face_deg_s = task.deg_s; break;
        case K::MoveToTarget: orders.move = M::ToTarget; orders.moving = &task; break;
        case K::Backpedal: orders.move = M::Backpedal; orders.moving = &task; break;
        case K::Orbit: orders.move = M::Orbit; orders.moving = &task; orders.clockwise = clockwise_; break;
        case K::Stop: orders.move = M::Stop; orders.moving = &task; break;
        case K::UseAbility:
            if (task.stop_movement) orders.move = M::Stop;
            break;
        default: break;
        }
    }

    std::vector<size_t> active_;
    std::vector<double> clocks_;
    std::map<std::string, double> armed_;
    double leaf_entered_ = 0;
    double spread_ = 0;
    bool clockwise_ = true;
    bool thrown_ = false;
    Status ability_ = Status::Running;
};

} // namespace aoc::world
