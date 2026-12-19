#include "features/dynamic_events/runtime/world_quest.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>

#include <fmt/format.h>

namespace aoc::dynamic_events {

using Json = nlohmann::json;

namespace {

constexpr int kMaxDepth = 32;
// A guard on one advance: the Firebrand lockout's 64 hours are 230400 ticks; ten times that is a loop.
constexpr size_t kMaxSteps = 5'000'000;

QuestStatus status_of(const std::string& name) {
    if (name == "Active") return QuestStatus::Active;
    if (name == "Completed") return QuestStatus::Completed;
    if (name == "Failed") return QuestStatus::Failed;
    if (name == "Expired") return QuestStatus::Expired;
    throw std::runtime_error("unknown quest status " + name);
}

// The prefix the runner gives a variable criterion so the dialogue evaluator's PlayerVariable hook answers it.
constexpr std::string_view kLocal = "local:", kWorld = "world:", kParticipants = "participants:", kArea = "area:";

Json time_json(double t, double offset) { return t == kNever ? Json(nullptr) : Json(t + offset); }
double time_of(const Json& v, double offset) { return v.is_null() ? kNever : v.get<double>() - offset; }

// A counting Custom objective whose rule reads a local of its quest (LocalQuestVariable >=, > or ==) counts that local,
// clamped to [0, the rule's value] -- the story quests' twin of this is StoryQuestBook::check_customs (#89). The
// client's tracker row draws a Custom objective's bar (ObjectiveType 9) from the objective's own Count variable over its
// rule's Criteria.Value, min(Count, Value) / Value clamped to [0, 1], never from the local (UNarrativeObjectiveItem's
// refresh, exe protocol-ref; it runs on Active, GlobalChange or CountChange: PROVEN, protocol analysis). Nothing set it before,
// so Harbinger P0's bar (P0_Bar, assault >= 100) went out as Count 0 and stood empty however high `assault` went (bug
// 2026-11-14, run 665: status said "P0's assault 20/100", the bar did not move). What retail's server holds mid-way is
// UNKNOWN (no capture has assault above 0): the clamp is INFERRED from the story quests' journal, and the bar is the
// same either way, as the client clamps too. No rule, CloneCount or expression in the data reads such an objective's
// Count (PROVEN, a scan of world-events.json), so no rule's answer moves. The local's change already put its quest in
// fx.changed; the line says what field 4 now carries.
void show_local(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, WorldQuestEffects& fx) {
    const auto& c = *o.criterion;
    if (c.kind != "LocalQuestVariable" && c.kind != "LocalVariable") return;
    if (c.op != "GreaterThanOrEqual" && c.op != "GreaterThan" && c.op != "Equal") return;
    const auto it = q.locals.find(c.variable);
    const int64_t value = it == q.locals.end() ? 0 : it->second;
    const int64_t top = std::clamp<int64_t>(c.value, 0, std::numeric_limits<uint32_t>::max());
    const auto shown = static_cast<uint32_t>(std::clamp<int64_t>(value, 0, top));
    if (shown == s.count) return;
    s.count = shown;
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} {}/{} (its {} is {})", o.name, shown, c.value, c.variable, value));
}

}  // namespace

const char* quest_status_name(QuestStatus status) {
    switch (status) {
    case QuestStatus::Active: return "Active";
    case QuestStatus::Completed: return "Completed";
    case QuestStatus::Failed: return "Failed";
    case QuestStatus::Expired: return "Expired";
    }
    return "Active";
}

ObjectiveRun* QuestRun::objective(uint64_t id) {
    for (auto& s : objectives)
        if (s.id == id) return &s;
    return nullptr;
}

const ObjectiveRun* QuestRun::objective(uint64_t id) const {
    for (const auto& s : objectives)
        if (s.id == id) return &s;
    return nullptr;
}

WorldQuestRun::WorldQuestRun(const WorldEventCatalog& catalog, uint64_t root, WorldQuestContext context)
    : catalog_(&catalog), root_(root), context_(std::move(context)) {
    if (!catalog_->quest(root_)) throw std::runtime_error("no quest " + id_text(root_) + " in the catalog");
}

// ---- inputs ----------------------------------------------------------------------------------------------------------

void WorldQuestRun::begin(double now) {
    now_ = now;
    ended_now_.clear();
}

void WorldQuestRun::end(WorldQuestEffects& fx) {
    settle_customs(fx);
    ended_now_.clear();
}

void WorldQuestRun::start(double now, WorldQuestEffects& fx) {
    if (!quests_.empty()) throw std::logic_error("a world quest run starts once");
    begin(now);
    next_tick_ = now + 1;
    start_quest(root_, fx);
    end(fx);
}

QuestRun& WorldQuestRun::start_quest(uint64_t quest_id, WorldQuestEffects& fx, int parent, uint64_t via, int depth) {
    const auto& quest = *catalog_->quest(quest_id);
    QuestRun q;
    q.quest = quest.id;
    q.parent = parent;
    q.via = via;
    if (context_.new_guid) q.guid = context_.new_guid();
    q.started_at = now_;
    for (const auto& v : quest.variables) q.locals[v.name] = v.value;
    for (const auto id : quest.objectives) {
        ObjectiveRun s;
        s.id = id;
        if (context_.new_guid) s.guid = context_.new_guid();
        if (const auto* o = catalog_->objective(id)) s.hidden = o->hidden;
        q.objectives.push_back(s);
    }
    // A deque: the references the callers hold to the quests already in it stay good.
    quests_.push_back(std::move(q));
    auto& made = quests_.back();
    fx.started.push_back(quest.id);
    fx.started_runs.push_back(quests_.size() - 1);
    fx.changed.insert(quest.id);
    if (parent >= 0)
        fx.said.push_back(fmt::format("{} \"{}\" starts, a stage of {} by {}", quest.name, quest.title,
                                      name_of(quests_[static_cast<size_t>(parent)].quest, 0), name_of(0, via)));
    else
        fx.said.push_back(fmt::format("{} \"{}\" starts", quest.name, quest.title));
    run_list(made, 0, Trigger::Start, quest.actions[Trigger::Start], {}, fx, depth);
    for (auto& s : made.objectives) {
        if (!made.active()) break;
        const auto* o = catalog_->objective(s.id);
        if (o && o->awake) activate(made, s, *o, /*quiet=*/true, fx, depth);
    }
    return made;
}

int WorldQuestRun::index_of(const QuestRun& q) const {
    for (size_t i = 0; i < quests_.size(); ++i)
        if (&quests_[i] == &q) return static_cast<int>(i);
    return -1;
}

void WorldQuestRun::advance(double now, WorldQuestEffects& fx) {
    for (size_t step = 0; step < kMaxSteps; ++step) {
        if (ended()) break;
        // Nothing counts and nothing is due: no kill, timer or player can end it, so it is over, at the moment the
        // last thing it waited for ended (M4a review issue 2: Goblin Counterattack's Kill fails on its 360 s timer,
        // its "Fail" objective succeeds 300 s later, and nothing follows; the run stood for good and held its later
        // slots). INFERRED: retail's run of it is over then too. It expires, as a timeout does.
        if (stranded()) {
            begin(now_);
            expire_quest(quests_.front(), "nothing counts in it and nothing is due", fx);
            end(fx);
            break;
        }
        constexpr double kNever = std::numeric_limits<double>::infinity();
        double timer_at = kNever, quest_at = kNever;
        QuestRun* timer_q = nullptr;
        ObjectiveRun* timer_s = nullptr;
        QuestRun* quest_q = nullptr;
        for (auto& q : quests_) {
            if (!q.active()) continue;
            for (auto& s : q.objectives)
                if (const auto at = ends_at(s); at && *at < timer_at) {
                    timer_at = *at;
                    timer_q = &q;
                    timer_s = &s;
                }
            if (const auto due = quest_timeout_at(q); due && *due < quest_at) {
                quest_at = *due;
                quest_q = &q;
            }
        }
        const double tick_at = has_tick_lists() ? next_tick_ : kNever;
        const double at = std::min({timer_at, quest_at, tick_at});
        if (at > now) break;
        begin(at);
        if (at == timer_at) {
            const auto* o = catalog_->objective(timer_s->id);
            const auto why = fmt::format("its {} s timer is up", o->timeout_s);
            if (o->succeed_on_timeout) succeed(*timer_q, *timer_s, why, fx, 1);
            else fail_objective(*timer_q, *timer_s, why, fx, 1);
        } else if (at == quest_at) {
            const auto* quest = catalog_->quest(quest_q->quest);
            const auto why = quest->ends_only_on_timeout
                                 ? fmt::format("its quest timeout of {} s is up", quest->timeout_s)
                                 : fmt::format("its quest timeout of {} s is up and nothing else can end the run: no "
                                               "participant and no timer (the server's safety net, an approximation)",
                                               quest->timeout_s);
            if (quest->succeed_on_timeout) complete_quest(*quest_q, why, fx, 1);
            else fail_quest(*quest_q, why, fx, 1);
        } else {
            next_tick_ += 1;
            // Every list is read before any runs: a tick action may start or end objectives.
            std::vector<std::pair<uint64_t, uint64_t>> ticking;
            for (const auto& q : quests_) {
                if (!q.active()) continue;
                if (!catalog_->quest(q.quest)->actions[Trigger::Tick].empty()) ticking.push_back({q.quest, 0});
                for (const auto& s : q.objectives)
                    if (s.counting())
                        if (const auto* o = catalog_->objective(s.id); o && !o->actions[Trigger::Tick].empty())
                            ticking.push_back({q.quest, s.id});
            }
            for (const auto& [quest_id, objective_id] : ticking) {
                auto* q = find_active(quest_id);
                if (!q) continue;
                if (!objective_id) {
                    run_list(*q, 0, Trigger::Tick, catalog_->quest(quest_id)->actions[Trigger::Tick], {}, fx, 1);
                    continue;
                }
                const auto* s = q->objective(objective_id);
                if (s && s->counting())
                    run_list(*q, objective_id, Trigger::Tick, catalog_->objective(objective_id)->actions[Trigger::Tick],
                             {}, fx, 1);
            }
        }
        end(fx);
        if (step + 1 == kMaxSteps) say_once("advance stopped after a guard of steps: a loop in the data?", fx);
    }
    now_ = std::max(now_, now);
    // No tick list: keep the tick clock just ahead of now, so one that starts later does not catch up a burst.
    if (next_tick_ <= now_) next_tick_ += std::floor(now_ - next_tick_) + 1;
}

bool WorldQuestRun::kill(double now, const std::function<bool(uint64_t objective)>& in_pool, WorldQuestEffects& fx) {
    begin(now);
    // The objectives counting before the death, read first: one it starts (the next wave, a stage) does not count it.
    std::vector<std::pair<size_t, uint64_t>> counting;
    for (size_t i = 0; i < quests_.size(); ++i) {
        const auto& q = quests_[i];
        if (!q.active()) continue;
        for (const auto& s : q.objectives) {
            const auto* o = catalog_->objective(s.id);
            if (o && o->type == WorldObjectiveType::Kill && s.counting() && in_pool(s.id)) counting.push_back({i, s.id});
        }
    }
    bool counted = false;
    for (const auto& [i, id] : counting) {
        auto& q = quests_[i];
        auto* s = q.objective(id);
        if (!q.active() || !s || !s->counting()) continue;
        add(q, *s, *catalog_->objective(id), 1, fx);
        counted = true;
    }
    end(fx);
    return counted;
}

bool WorldQuestRun::health_tracker(const WorldObjective& o) { return o.count == 100 && o.display_flavor == 17; }

bool WorldQuestRun::defend(double now, const DefendCensusFn& census, WorldQuestEffects& fx) {
    begin(now);
    // Read first: an end may start the next stage, whose own trackers are asked on the next call.
    std::vector<std::pair<size_t, uint64_t>> counting;
    for (size_t i = 0; i < quests_.size(); ++i) {
        const auto& q = quests_[i];
        if (!q.active()) continue;
        for (const auto& s : q.objectives)
            if (const auto* o = catalog_->objective(s.id); o && o->type == WorldObjectiveType::DefendNPC && s.counting())
                counting.push_back({i, s.id});
    }
    bool changed = false;
    for (const auto& [i, id] : counting) {
        auto& q = quests_[i];
        auto* s = q.objective(id);
        if (!q.active() || !s || !s->counting()) continue;
        const auto& o = *catalog_->objective(id);
        const auto c = census(q, *s, o);
        if (!c) continue;  // held
        const uint32_t target = std::max<uint32_t>(1, o.count);
        const bool by_health = health_tracker(o) && c->health;
        const uint32_t count =
            by_health ? static_cast<uint32_t>(std::clamp(std::lround(100.0 * (1.0 - *c->health)), 0L, 100L))
                      : static_cast<uint32_t>(std::min<size_t>(target, c->gone));
        if (count != s->count) {
            // A health tracker is said by tens: its count moves with every blow.
            if (!by_health || count / 10 != s->count / 10 || count == target)
                fx.said.push_back(by_health ? fmt::format("{} {}/{} (health {:.0f}%)", o.name, count, target,
                                                          100.0 * *c->health)
                                            : fmt::format("{} {}/{} ({} of {} gone)", o.name, count, target, c->gone,
                                                          c->stood));
            s->count = count;
            fx.changed.insert(q.quest);
            changed = true;
        }
        if (c->stood == 0 || c->alive || c->waiting) continue;
        say_once("DefendNPC: an objective whose tracked members are all gone fails if it has on_failure actions, and "
                 "succeeds otherwise (DESIGN.md 2.3.9, INFERRED from the trigger lists)",
                 fx);
        const auto why = fmt::format("every member it tracks is gone, {} of {}", c->gone, c->stood);
        if (!o.actions[Trigger::Failure].empty()) fail_objective(q, *s, why + "; it has on_failure actions", fx, 1);
        else succeed(q, *s, why, fx, 1);
        changed = true;
    }
    end(fx);
    return changed;
}

bool WorldQuestRun::credit(double now, WorldObjectiveType type, uint32_t n,
                           const std::function<bool(const WorldObjective& o)>& matches, WorldQuestEffects& fx) {
    begin(now);
    std::vector<std::pair<size_t, uint64_t>> counting;
    for (size_t i = 0; i < quests_.size(); ++i) {
        const auto& q = quests_[i];
        if (!q.active()) continue;
        for (const auto& s : q.objectives)
            if (const auto* o = catalog_->objective(s.id); o && o->type == type && s.counting() && matches(*o))
                counting.push_back({i, s.id});
    }
    bool counted = false;
    for (const auto& [i, id] : counting) {
        auto& q = quests_[i];
        auto* s = q.objective(id);
        if (!q.active() || !s || !s->counting()) continue;
        add(q, *s, *catalog_->objective(id), n, fx);
        counted = true;
    }
    end(fx);
    return counted;
}

void WorldQuestRun::join(const std::string& who, double now, WorldQuestEffects& fx) {
    begin(now);
    ListContext lc{who, false};
    // By index: a list may start a stage, and a push_back moves a deque's iterators (not its elements).
    for (size_t qi = 0, n = quests_.size(); qi < n; ++qi) {
        auto& q = quests_[qi];
        if (!q.active()) continue;
        run_list(q, 0, Trigger::Join, catalog_->quest(q.quest)->actions[Trigger::Join], lc, fx, 1);
        for (size_t i = 0; i < q.objectives.size() && q.active(); ++i) {
            const auto id = q.objectives[i].id;
            const auto* o = catalog_->objective(id);
            if (o && q.objectives[i].counting()) run_list(q, id, Trigger::Join, o->actions[Trigger::Join], lc, fx, 1);
        }
    }
    end(fx);
}

void WorldQuestRun::leave(const std::string& who, double now, WorldQuestEffects& fx) {
    begin(now);
    ListContext lc{who, false};
    for (size_t qi = 0, n = quests_.size(); qi < n; ++qi) {
        auto& q = quests_[qi];
        if (!q.active()) continue;
        run_list(q, 0, Trigger::Leave, catalog_->quest(q.quest)->actions[Trigger::Leave], lc, fx, 1);
        for (size_t i = 0; i < q.objectives.size() && q.active(); ++i) {
            const auto id = q.objectives[i].id;
            const auto* o = catalog_->objective(id);
            if (o && q.objectives[i].counting()) run_list(q, id, Trigger::Leave, o->actions[Trigger::Leave], lc, fx, 1);
        }
    }
    end(fx);
}

void WorldQuestRun::complete(double now, WorldQuestEffects& fx) {
    begin(now);
    if (!quests_.empty()) complete_quest(quests_.front(), "a GM completes it", fx, 1);
    end(fx);
}

void WorldQuestRun::fail(double now, WorldQuestEffects& fx) {
    begin(now);
    if (!quests_.empty()) fail_quest(quests_.front(), "a GM fails it", fx, 1);
    end(fx);
}

void WorldQuestRun::expire(double now, WorldQuestEffects& fx) {
    begin(now);
    if (!quests_.empty()) expire_quest(quests_.front(), "it expires", fx);
    end(fx);
}

uint64_t WorldQuestRun::skip(uint64_t objective, double now, WorldQuestEffects& fx) {
    begin(now);
    uint64_t done = 0;
    if (!quests_.empty() && quests_.front().active()) {
        if (objective) {
            for (size_t qi = 0; qi < quests_.size() && !done; ++qi)
                if (auto* s = quests_[qi].active() ? quests_[qi].objective(objective) : nullptr; s && s->counting())
                    if (succeed(quests_[qi], *s, "a GM skips it", fx, 1)) done = objective;
        } else {
            const auto candidates = skip_candidates();
            // The first that takes the run on: it does not fail or expire it, nor leave it with nothing counting.
            // None does (a stage whose only way on is its data's own FailQuest): the first, as the data goes.
            size_t pick = 0;
            for (size_t i = 0; i < candidates.size(); ++i)
                if (skip_goes_on(candidates[i].first, candidates[i].second)) {
                    pick = i;
                    break;
                }
            if (!candidates.empty()) {
                const auto [qi, id] = candidates[pick];
                if (succeed(quests_[qi], *quests_[qi].objective(id), "a GM skips it", fx, 1)) done = id;
            }
        }
    }
    end(fx);
    return done;
}

namespace {

// What players do in the world: a GM's skip stands in for them before any rule or timer of the stage.
bool players_do(WorldObjectiveType type) {
    switch (type) {
    case WorldObjectiveType::Kill:
    case WorldObjectiveType::DefendNPC:
    case WorldObjectiveType::TurnIn:
    case WorldObjectiveType::UseAbility:
    case WorldObjectiveType::Dialogue:
    case WorldObjectiveType::Gather:
    case WorldObjectiveType::Interact: return true;
    default: return false;
    }
}

}  // namespace

bool WorldQuestRun::protects(const WorldObjective& o) const {
    if (o.type != WorldObjectiveType::DefendNPC) return false;
    if (!o.actions[Trigger::Failure].empty()) return true;
    const auto fail = [](std::string_view text) {
        for (size_t i = 0; i + 4 <= text.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(text[i])) == 'f' &&
                std::tolower(static_cast<unsigned char>(text[i + 1])) == 'a' &&
                std::tolower(static_cast<unsigned char>(text[i + 2])) == 'i' &&
                std::tolower(static_cast<unsigned char>(text[i + 3])) == 'l')
                return true;
        return false;
    };
    for (const auto& a : o.actions[Trigger::Success]) {
        if (fail(a.variable)) return true;
        if (const auto* target = a.objective ? catalog_->objective(a.objective) : nullptr; target && fail(target->name))
            return true;
    }
    return false;
}

std::vector<std::pair<size_t, uint64_t>> WorldQuestRun::skip_candidates() const {
    // A SubQuest objective whose stage runs is not one: the step is inside that stage. Succeeding it stopped the stage
    // without its own "completes the quest" rule, whose on_success opens the next stage (M4a review: 15 of the 17
    // stranded with nothing counting). In the order tried:
    //   0 a reward (ContainerReward): the reward is taken;
    //   1, 2 what players do (Kill, DefendNPC, ...), needed then optional: a stage's kills, whose on_success counts
    //     towards its rule. M4b: not a DefendNPC objective players protect (`protects`): its success is its members'
    //     deaths;
    //   3 a timer that succeeds, in a quest with nothing for players to do (a pause, a cooldown) but protect: it is up
    //     now -- the defence held (Rosefall's "Time to Defend"). Not in a wave's stage, whose timer is its way to the
    //     Failure stage;
    //   4 a rule that completes its quest;
    //   5 anything else needed.
    std::array<std::vector<std::pair<size_t, uint64_t>>, 6> tiers;
    for (size_t qi = 0; qi < quests_.size(); ++qi) {
        const auto& q = quests_[qi];
        if (!q.active()) continue;
        bool for_players = false;
        for (const auto& s : q.objectives)
            if (const auto* o = catalog_->objective(s.id); o && players_do(o->type) && !protects(*o)) for_players = true;
        for (const auto& s : q.objectives) {
            const auto* o = catalog_->objective(s.id);
            if (!o || !s.counting()) continue;
            if (o->type == WorldObjectiveType::SubQuest) {
                bool staged = false;
                for (const auto& other : quests_)
                    staged |= other.active() && other.parent == static_cast<int>(qi) && other.via == s.id;
                if (staged) continue;
            }
            size_t tier = 6;
            if (o->type == WorldObjectiveType::ContainerReward) tier = 0;
            else if (protects(*o)) continue;
            else if (players_do(o->type)) tier = o->optional ? 2 : 1;
            else if (!for_players && o->timeout_s > 0 && o->succeed_on_timeout) tier = 3;
            else if (o->completes_quest) tier = 4;
            else if (!o->optional) tier = 5;
            if (tier < tiers.size()) tiers[tier].push_back({qi, s.id});
        }
    }
    std::vector<std::pair<size_t, uint64_t>> out;
    for (const auto& tier : tiers) out.insert(out.end(), tier.begin(), tier.end());
    return out;
}

bool WorldQuestRun::skip_goes_on(size_t qi, uint64_t objective) const {
    WorldQuestRun copy = *this;
    copy.context_.set_world_variable = nullptr;
    copy.context_.set_area_variable = nullptr;
    copy.context_.new_guid = nullptr;
    WorldQuestEffects fx;
    copy.begin(now_);
    auto* s = copy.quests_[qi].objective(objective);
    const bool ok = s && copy.succeed(copy.quests_[qi], *s, "a GM skips it", fx, 1);
    copy.end(fx);
    if (!ok) return false;
    if (copy.ended()) return copy.status() == QuestStatus::Completed;
    return !copy.stranded();
}

bool WorldQuestRun::stranded() const {
    if (quests_.empty() || ended()) return false;
    for (const auto& q : quests_)
        if (q.active())
            for (const auto& s : q.objectives)
                if (s.counting()) return false;
    return !next_due();
}

bool WorldQuestRun::jump_to(uint64_t objective, double now, WorldQuestEffects& fx) {
    if (quests_.empty() || !quests_.front().active()) return false;
    auto& q = quests_.front();
    auto* target = q.objective(objective);
    const auto* o = catalog_->objective(objective);
    if (!target || !o || left_out(q.quest, objective)) return false;
    begin(now);
    for (auto& s : q.objectives) {
        if (&s == target || !s.counting()) continue;
        s.active = false;
        s.ended_at = now_;
        fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
        fx.spawns.push_back({SpawnOp::Kind::RetireOwner, q.quest, s.id});
        fx.said.push_back(fmt::format("{} stops: a GM jumps to {}", name_of(q.quest, s.id), o->name));
        cleanup(q, s, fx);
        stop_stages(q, s.id, "a GM jumps to " + o->name, fx);
    }
    target->hidden = false;
    activate(q, *target, *o, false, fx, 1);
    target->awake = true;
    fx.changed.insert(q.quest);
    end(fx);
    return true;
}

void WorldQuestRun::fast_forward(double seconds) {
    if (seconds <= 0) return;
    for (auto& q : quests_) {
        q.started_at -= seconds;
        if (q.ended_at != kNever) q.ended_at -= seconds;
        for (auto& s : q.objectives) {
            if (s.started_at != kNever) s.started_at -= seconds;
            if (s.ended_at != kNever) s.ended_at -= seconds;
        }
    }
    next_tick_ -= seconds;
}

// ---- the rules ---------------------------------------------------------------------------------------------------------

QuestRun* WorldQuestRun::find_active(uint64_t quest, uint64_t scope) {
    QuestRun* any = nullptr;
    for (auto& q : quests_) {
        if (q.quest != quest || !q.active()) continue;
        if (!scope || q.via == scope) return &q;
        if (!any) any = &q;
    }
    return any;
}

const QuestRun* WorldQuestRun::quest(uint64_t id) const {
    const QuestRun* latest = nullptr;
    for (const auto& q : quests_) {
        if (q.quest != id) continue;
        if (q.active()) return &q;
        latest = &q;
    }
    return latest;
}

const QuestRun* WorldQuestRun::parent_of(const QuestRun& stage) const {
    if (stage.parent < 0 || static_cast<size_t>(stage.parent) >= quests_.size()) return nullptr;
    return &quests_[static_cast<size_t>(stage.parent)];
}

int64_t WorldQuestRun::local(std::string_view name) const {
    if (quests_.empty()) return 0;
    const auto it = quests_.front().locals.find(name);
    return it == quests_.front().locals.end() ? 0 : it->second;
}

std::optional<double> WorldQuestRun::ends_at(const ObjectiveRun& s) const {
    if (!s.counting() || s.started_at == kNever) return std::nullopt;
    const auto* o = catalog_->objective(s.id);
    if (!o || o->timeout_s <= 0) return std::nullopt;
    return s.started_at + o->timeout_s;
}

bool WorldQuestRun::timer_pending() const {
    for (const auto& q : quests_)
        if (q.active())
            for (const auto& s : q.objectives)
                if (ends_at(s)) return true;
    return false;
}

// D10, revised 2026-11-23. The data contradicts enforcing a quest's own Timeout: 293 of the 339 quests with one hold
// exactly 600 s (the editor's default), and 29 stages hold objective timers longer than it -- The Loam Kings' Stage4_Reset
// counts 21300 s inside a 600 s stage (design/world-events.json:115585), Eyes in the Canopy's CooldownStage 21000 s,
// Igneous Uprising's 21300 s -- which could never fire under it. So a quest's Timeout ends it only when nothing else can:
// its stage is one only its Timeout ends (ends_only_on_timeout, the data's own path), or -- the event's own
// enforce_stage_timeout, the server's safety net, an approximation -- no objective timer runs anywhere in the run and no
// player takes part, so nobody and nothing could ever end it. A net that opens late (the last participant left after the
// Timeout) closes the quest at once.
std::optional<double> WorldQuestRun::quest_timeout_at(const QuestRun& q) const {
    const auto* quest = catalog_->quest(q.quest);
    if (!quest || quest->timeout_s <= 0) return std::nullopt;
    const double at = q.started_at + quest->timeout_s;
    if (quest->ends_only_on_timeout) return at;
    if (!context_.enforce_quest_timeout || timer_pending()) return std::nullopt;
    if (context_.participants && context_.participants() > 0) return std::nullopt;
    return std::max(at, now_);
}

std::optional<double> WorldQuestRun::next_due() const {
    std::optional<double> best;
    const auto take = [&best](double t) {
        if (!best || t < *best) best = t;
    };
    for (const auto& q : quests_) {
        if (!q.active()) continue;
        for (const auto& s : q.objectives)
            if (const auto at = ends_at(s)) take(*at);
        if (const auto due = quest_timeout_at(q)) take(*due);
    }
    if (has_tick_lists()) take(next_tick_);
    return best;
}

std::optional<double> WorldQuestRun::ends_by(double horizon) const {
    if (ended()) return root().ended_at;
    WorldQuestRun copy = *this;
    copy.context_.set_world_variable = nullptr;
    copy.context_.set_area_variable = nullptr;
    copy.context_.new_guid = nullptr;
    WorldQuestEffects fx;
    copy.advance(horizon, fx);
    if (!copy.ended()) return std::nullopt;
    return copy.root().ended_at;
}

bool WorldQuestRun::has_tick_lists() const {
    for (const auto& q : quests_) {
        if (!q.active()) continue;
        if (!catalog_->quest(q.quest)->actions[Trigger::Tick].empty()) return true;
        for (const auto& s : q.objectives)
            if (s.counting())
                if (const auto* o = catalog_->objective(s.id); o && !o->actions[Trigger::Tick].empty()) return true;
    }
    return false;
}

std::string WorldQuestRun::name_of(uint64_t quest, uint64_t objective) const {
    if (objective)
        if (const auto* o = catalog_->objective(objective)) return o->name;
    if (const auto* q = catalog_->quest(quest)) return q->name;
    return id_text(objective ? objective : quest);
}

void WorldQuestRun::say_once(const std::string& line, WorldQuestEffects& fx) {
    if (said_once_.insert(line).second) fx.said.push_back(line);
}

bool WorldQuestRun::left_out(uint64_t quest, uint64_t objective) {
    if (!context_.left_out || !context_.left_out(quest, objective)) return false;
    ++left_out_asked_;
    return true;
}

void WorldQuestRun::activate(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool quiet, WorldQuestEffects& fx,
                             int depth) {
    // Harbinger H0: an objective the run leaves out never starts (an awake one at its quest's start, or one a list
    // activates).
    if (left_out(q.quest, o.id)) return;
    // Done, or stopped by a GM's jump away (not active, its on_start run): it starts again, on_start and all. Without
    // the second, `!worldevent stage goblin 2` then `stage goblin 1` left the Kill stage up with no goblin (trial F4).
    if (s.done() || (!s.active && s.started)) {
        s.completed = s.succeeded = s.failed = false;
        s.count = 0;
        s.started = false;
        s.started_at = s.ended_at = kNever;
        fx.said.push_back(fmt::format("{} starts again", o.name));
    }
    if (s.active) {
        s.awake = true;
        return;
    }
    begin_objective(q, s, o, quiet, !s.started, fx, depth);
}

void WorldQuestRun::begin_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool quiet,
                                    bool run_on_start, WorldQuestEffects& fx, int depth) {
    s.awake = s.active = true;
    s.started_at = now_;
    s.ended_at = kNever;
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} \"{}\" is active", o.name, o.text));
    if (run_on_start) {
        s.started = true;
        run_list(q, s.id, Trigger::Start, o.actions[Trigger::Start], {std::string(), quiet}, fx, depth + 1);
    }
    if (o.type == WorldObjectiveType::SubQuest && s.counting() && q.active()) start_stage(q, s, o, fx, depth + 1);
    if (o.type == WorldObjectiveType::ContainerReward && s.counting() && q.active())
        fx.reward_stages.push_back({static_cast<size_t>(index_of(q)), s.id});
    // M4b: an empty predicate expression holds when it activates (WorldObjective::holds_at_once, INFERRED).
    if (o.holds_at_once && s.counting() && q.active())
        succeed(q, s, "its rule is the editor's empty one and it has no timer: it holds at once (INFERRED)", fx,
                depth + 1);
}

void WorldQuestRun::start_stage(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, WorldQuestEffects& fx,
                                int depth) {
    if (depth > kMaxDepth) {
        say_once(fmt::format("{}: stages nested {} deep; stopped", o.name, depth), fx);
        return;
    }
    if (!o.sub_quest || !catalog_->quest(o.sub_quest)) {
        say_once(fmt::format("{}: its stage quest {} is not in the catalog; nothing starts", o.name,
                             id_text(o.sub_quest)),
                 fx);
        return;
    }
    const int parent = index_of(q);
    const uint64_t via = s.id;
    start_quest(o.sub_quest, fx, parent, via, depth + 1);
    // `q` and `s` are still good: the run's quests are a deque, and a push_back keeps its elements where they are.
    if (!o.sub_quest_data.wait && s.counting() && q.active())
        succeed(q, s, "its stage started and it does not wait", fx, depth + 1);
}

void WorldQuestRun::stop_stages(const QuestRun& q, uint64_t objective, const std::string& why,
                                WorldQuestEffects& fx) {
    const int parent = index_of(q);
    if (parent < 0) return;
    for (auto& other : quests_)
        if (other.active() && other.parent == parent && other.via == objective) expire_quest(other, why, fx);
}

void WorldQuestRun::tell_parent(const QuestRun& stage, WorldQuestEffects& fx, int depth) {
    if (stage.parent < 0 || stage.status == QuestStatus::Expired || static_cast<size_t>(stage.parent) >= quests_.size())
        return;
    auto& parent = quests_[static_cast<size_t>(stage.parent)];
    if (!parent.active()) return;
    auto* s = parent.objective(stage.via);
    if (!s || s->done()) return;
    const auto stage_name = name_of(stage.quest, 0);
    if (stage.status == QuestStatus::Completed) succeed(parent, *s, "its stage " + stage_name + " completed", fx, depth);
    else fail_objective(parent, *s, "its stage " + stage_name + " failed", fx, depth);
}

void WorldQuestRun::reset_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, bool rerun_on_start,
                                    WorldQuestEffects& fx, int depth) {
    if (left_out(q.quest, o.id)) return;
    const bool was_live = s.active || s.done();
    stop_stages(q, s.id, o.name + " is reset", fx);
    s.completed = s.succeeded = s.failed = false;
    s.count = 0;
    fx.changed.insert(q.quest);
    if (!was_live) {
        fx.said.push_back(o.name + " is reset (it had not started)");
        return;
    }
    if (s.active) fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
    s.active = false;
    fx.said.push_back(fmt::format("{} is reset{}", o.name, rerun_on_start ? "" : " (its on_start is not run again)"));
    begin_objective(q, s, o, false, rerun_on_start, fx, depth);
}

void WorldQuestRun::deactivate_objective(QuestRun& q, ObjectiveRun& s, const WorldObjective& o,
                                         WorldQuestEffects& fx) {
    if (!s.active && !s.awake && !s.started) return;
    stop_stages(q, s.id, o.name + " is deactivated", fx);
    if (s.active) {
        fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
        if (s.ended_at == kNever || s.ended_at < s.started_at) s.ended_at = now_;
        cleanup(q, s, fx);
    }
    s.active = s.awake = s.started = false;
    fx.changed.insert(q.quest);
    fx.said.push_back(o.name + " is deactivated");
}

void WorldQuestRun::add(QuestRun& q, ObjectiveRun& s, const WorldObjective& o, uint32_t n, WorldQuestEffects& fx) {
    if (!s.counting() || !n) return;
    const uint32_t target = std::max<uint32_t>(1, o.count);
    s.count = std::min(target, s.count + n);
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} {}/{}", o.name, s.count, target));
    if (s.count >= target) succeed(q, s, fmt::format("its count of {} is met", target), fx, 1);
}

bool WorldQuestRun::succeed(QuestRun& q, ObjectiveRun& s, const std::string& why, WorldQuestEffects& fx, int depth) {
    if (s.done() || !q.active()) return false;
    const auto* o = catalog_->objective(s.id);
    if (!o || left_out(q.quest, s.id)) return false;
    if (!ended_now_.insert({q.quest, s.id}).second) {
        say_once(fmt::format("{}: a loop in its actions ends it again in one step; stopped", o->name), fx);
        return false;
    }
    s.completed = s.succeeded = true;
    s.active = false;
    s.awake = true;
    s.ended_at = now_;
    if (s.started_at == kNever) s.started_at = now_;
    fx.changed.insert(q.quest);
    fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
    fx.said.push_back(fmt::format("{} succeeds ({})", o->name, why));
    cleanup(q, s, fx);
    // A stage its objective waits for and that still runs (a GM skip, a SucceedObjective) goes with it. One that does
    // not wait was let go when it started.
    if (o->sub_quest_data.wait) stop_stages(q, s.id, o->name + " succeeded before its stage did", fx);
    run_list(q, s.id, Trigger::Success, o->actions[Trigger::Success], {}, fx, depth + 1);
    after_success(q, *o, fx, depth + 1);
    return true;
}

void WorldQuestRun::after_success(QuestRun& q, const WorldObjective& o, WorldQuestEffects& fx, int depth) {
    if (!q.active()) return;
    if (o.completes_quest) {
        if (sweeping_ >= 0 && sweeping_ == index_of(q)) {
            sweep_completions_.push_back(o.name);  // settle_customs completes it after its sweep
            return;
        }
        complete_quest(q, o.name + " completes it", fx, depth);
        return;
    }
    const auto* quest = catalog_->quest(q.quest);
    if (quest->completes_by_objective) return;
    for (const auto& each : q.objectives) {
        const auto* d = catalog_->objective(each.id);
        if (d && !d->optional && !each.succeeded) return;
    }
    complete_quest(q, "every objective it needs has succeeded", fx, depth);
}

bool WorldQuestRun::fail_objective(QuestRun& q, ObjectiveRun& s, const std::string& why, WorldQuestEffects& fx,
                                   int depth) {
    if (s.done() || !q.active()) return false;
    const auto* o = catalog_->objective(s.id);
    if (!o || left_out(q.quest, s.id)) return false;
    if (!ended_now_.insert({q.quest, s.id}).second) {
        say_once(fmt::format("{}: a loop in its actions ends it again in one step; stopped", o->name), fx);
        return false;
    }
    s.failed = true;
    s.completed = s.succeeded = false;
    s.active = false;
    s.ended_at = now_;
    fx.changed.insert(q.quest);
    fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
    fx.said.push_back(fmt::format("{} fails ({})", o->name, why));
    cleanup(q, s, fx);
    stop_stages(q, s.id, o->name + " failed", fx);
    run_list(q, s.id, Trigger::Failure, o->actions[Trigger::Failure], {}, fx, depth + 1);
    // An objective the quest needs fails, and its data does nothing about it: the quest fails. Without this the run
    // stands for good with nothing counting -- the first waves of Anklebiters (600 s), Arbor Overrun and Grumpy Grem
    // Outbreak (2400 s) fail on their timers with no on_failure list. INFERRED: retail's Arbor Overrun ended with
    // Event_Toast_Expired (WIRE.md Q3, event_expired pkt329), and the only end of its tree that is not a success is a
    // wave's timer. A list that does something (the FTUE goblins' next stage, a FailQuest) is the data's own answer.
    if (q.active() && !o->optional && o->actions[Trigger::Failure].empty())
        fail_quest(q, o->name + " failed and the quest needs it", fx, depth + 1);
    return true;
}

void WorldQuestRun::complete_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth) {
    if (!q.active()) return;
    const auto* quest = catalog_->quest(q.quest);
    q.status = QuestStatus::Completed;
    q.ended_at = now_;
    q.end_why = why;
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} \"{}\" is completed ({})", quest->name, quest->title, why));
    run_list(q, 0, Trigger::Success, quest->actions[Trigger::Success], {}, fx, depth + 1);
    exit_quest(q, fx, depth + 1);
}

void WorldQuestRun::fail_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth) {
    if (!q.active()) return;
    const auto* quest = catalog_->quest(q.quest);
    q.status = QuestStatus::Failed;
    q.ended_at = now_;
    q.end_why = why;
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} \"{}\" fails ({})", quest->name, quest->title, why));
    run_list(q, 0, Trigger::Failure, quest->actions[Trigger::Failure], {}, fx, depth + 1);
    exit_quest(q, fx, depth + 1);
}

void WorldQuestRun::expire_quest(QuestRun& q, const std::string& why, WorldQuestEffects& fx, int depth) {
    if (!q.active()) return;
    const auto* quest = catalog_->quest(q.quest);
    q.status = QuestStatus::Expired;
    q.ended_at = now_;
    q.end_why = why;
    fx.changed.insert(q.quest);
    fx.said.push_back(fmt::format("{} \"{}\" expires ({})", quest->name, quest->title, why));
    // M4c review issue 1: the root's end leaves the world variables its on_failure list sets.
    if (index_of(q) == 0)
        for (const auto& [name, value] : ended_world_values(*catalog_, q.quest)) {
            if (context_.set_world_variable) context_.set_world_variable(name, value);
            fx.world_variables.push_back({name, value});
            fx.said.push_back(fmt::format("{} expired: SetWorldVariable {} = {}, as its on_failure sets it (its end)",
                                          quest->name, name, value));
        }
    exit_quest(q, fx, depth + 1);
}

std::vector<std::pair<std::string, int64_t>> WorldQuestRun::ended_world_values(const WorldEventCatalog& catalog,
                                                                              uint64_t root) {
    std::vector<std::pair<std::string, int64_t>> out;
    const auto* quest = catalog.quest(root);
    if (!quest) return out;
    for (const auto& a : quest->actions[Trigger::Failure])
        if (a.type == WorldActionType::SetWorldVariable && !a.condition && !a.variable.empty())
            out.emplace_back(a.variable, a.value);
    return out;
}

void WorldQuestRun::cleanup(const QuestRun& q, const ObjectiveRun& s, WorldQuestEffects& fx) {
    const auto* o = catalog_->objective(s.id);
    if (!o || !o->cleanup_actions_on_complete) return;
    GrantOp op;
    op.kind = GrantOp::Kind::Cleanup;
    op.quest_index = static_cast<size_t>(index_of(q));
    op.objective = s.id;
    fx.grants.push_back(std::move(op));
}

void WorldQuestRun::exit_quest(QuestRun& q, WorldQuestEffects& fx, int depth) {
    for (auto& s : q.objectives) {
        if (!s.active) continue;
        s.active = false;
        if (s.ended_at == kNever || s.ended_at < s.started_at) s.ended_at = now_;
        fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, s.id});
        cleanup(q, s, fx);
    }
    fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, 0});
    fx.spawns.push_back({SpawnOp::Kind::QuestExited, q.quest, 0});
    fx.ended.push_back(q.quest);
    const int index = index_of(q);
    fx.ended_runs.push_back(static_cast<size_t>(index));
    if (index == 0) {
        fx.root_ended = true;
        // The stages the root started end with it.
        for (auto& other : quests_)
            if (&other != &q && other.active()) expire_quest(other, "its event ended", fx, depth);
        return;
    }
    if (const auto* qd = catalog_->quest(q.quest); qd && qd->cleanup_spawns_on_exit)
        retire_stage_root_spawns(*qd, fx);
    // The stages this one started end with it; then its SubQuest objective hears how it ended.
    for (auto& other : quests_)
        if (other.active() && other.parent == index) expire_quest(other, "the stage that started it ended", fx, depth);
    tell_parent(q, fx, depth);
}

void WorldQuestRun::retire_stage_root_spawns(const WorldQuest& stage_def, WorldQuestEffects& fx) {
    if (quests_.empty() || !quests_.front().active()) return;
    auto& root = quests_.front();
    const auto* root_def = catalog_->quest(root.quest);
    if (!root_def) return;

    const auto visit_actions = [this](const WorldQuest& qd, const auto& fn) {
        for (const auto& list : qd.actions.lists)
            for (const auto& a : list) fn(a);
        for (const auto oid : qd.objectives) {
            const auto* o = catalog_->objective(oid);
            if (!o) continue;
            for (const auto& list : o->actions.lists)
                for (const auto& a : list) fn(a);
        }
    };

    std::set<uint64_t> activated_by_stage;
    visit_actions(stage_def, [&](const WorldAction& a) {
        if (a.type == WorldActionType::ActivateObjective && a.objective != 0 && a.quest == root.quest)
            activated_by_stage.insert(a.objective);
    });
    if (activated_by_stage.empty()) return;

    struct Candidate {
        ObjectiveRun* state;
        const WorldObjective* def;
        std::set<uint64_t> sets;
    };
    std::vector<Candidate> candidates;
    for (auto& rs : root.objectives) {
        if (!rs.counting() || !activated_by_stage.count(rs.id)) continue;
        const auto* ro = catalog_->objective(rs.id);
        if (!ro || ro->type == WorldObjectiveType::ContainerReward || ro->completes_quest) continue;
        std::set<uint64_t> sets;
        for (const auto& a : ro->actions[Trigger::Start])
            if (a.type == WorldActionType::ActivateSpawns)
                for (const auto& sp : a.spawns)
                    if (sp.set) sets.insert(sp.set);
        if (sets.empty()) continue;
        bool has_empty_deactivate = false;
        for (const auto& a : ro->actions[Trigger::Success])
            if (a.type == WorldActionType::DeactivateSpawns && a.spawns.empty()) {
                has_empty_deactivate = true;
                break;
            }
        if (!has_empty_deactivate) continue;
        candidates.push_back({&rs, ro, std::move(sets)});
    }
    if (candidates.empty()) return;

    std::set<uint64_t> stage_defend_sets;
    for (const auto oid : stage_def.objectives) {
        const auto* o = catalog_->objective(oid);
        if (o && o->type == WorldObjectiveType::DefendNPC && o->defend)
            for (const auto s : o->defend->sets) stage_defend_sets.insert(s);
    }
    if (stage_defend_sets.empty()) return;

    // Walk the event's quest tree from root to preserve any root spawn objective that has an explicit lifecycle action
    // (Succeed/Fail/DeactivateObjective) or whose sets are tracked by another stage.
    std::vector<uint64_t> queue{root.quest};
    std::set<uint64_t> visited{root.quest};
    std::set<uint64_t> explicitly_ended;
    std::set<uint64_t> other_tracked_sets;
    for (size_t head = 0; head < queue.size(); ++head) {
        const auto* qd = catalog_->quest(queue[head]);
        if (!qd) continue;
        visit_actions(*qd, [&](const WorldAction& a) {
            if ((a.type == WorldActionType::SucceedObjective || a.type == WorldActionType::FailObjective ||
                 a.type == WorldActionType::DeactivateObjective) &&
                a.objective != 0 && (a.quest == root.quest || (a.quest == 0 && qd->id == root.quest)))
                explicitly_ended.insert(a.objective);
        });
        for (const auto oid : qd->objectives) {
            const auto* o = catalog_->objective(oid);
            if (!o) continue;
            if (o->sub_quest && visited.insert(o->sub_quest).second) queue.push_back(o->sub_quest);
            if (qd->id == stage_def.id) continue;
            if (o->type == WorldObjectiveType::DefendNPC && o->defend)
                for (const auto s : o->defend->sets) other_tracked_sets.insert(s);
            if (o->type == WorldObjectiveType::Kill && o->kill)
                for (const auto s : o->kill->sets) other_tracked_sets.insert(s);
        }
    }

    for (const auto& c : candidates) {
        if (explicitly_ended.count(c.def->id)) continue;
        bool tracked_here = false, tracked_elsewhere = false;
        for (const auto s : c.sets) {
            if (stage_defend_sets.count(s)) tracked_here = true;
            if (other_tracked_sets.count(s)) tracked_elsewhere = true;
        }
        if (!tracked_here || tracked_elsewhere) continue;
        deactivate_objective(root, *c.state, *c.def, fx);
        fx.spawns.push_back({SpawnOp::Kind::RetireOwner, root.quest, c.def->id});
        fx.said.push_back(fmt::format("{} retired with {}", c.def->name, stage_def.name));
    }
}

// The Custom objectives whose rules hold succeed, in each quest's order. One that completes its quest does so once the
// quest's sweep is done: the objectives after it whose rules hold in the same sweep succeed first (M4a, INFERRED). Iguana
// Steaks' "Meal Prep" holds its BeginEvent predicate (completes_quest) before the two predicates that activate the
// root's spawns of its 18 iguanas and its camp; completed under them, nothing stood, and "Make Dinner" waited for 50
// kills of nothing for good. Retail stands the iguanas, or the event could never be done.
// M4b review issue 2: a second Custom that would complete the same quest in that sweep is not run -- the quest is
// already completing, and only one objective completes it (INFERRED). Kingfish's "In Progress" holds its
// ProgressToWave1 predicate (completes_quest: Wave 1 starts) and then its IdleReset predicate, whose rule reads its own
// NumObjectiveCompletions >= 0, which nothing raises and which holds at once; run as well, IdleReset started the Active
// stage again, which started "In Progress" again, every second of every run (594 cycles, 12,495 log lines, a field-32
// add and delete a second to every connection) until a wave's 600 s Timeout failed it. Said once per run.
void WorldQuestRun::settle_customs(WorldQuestEffects& fx) {
    for (int pass = 0; pass < 8; ++pass) {
        bool any = false;
        for (size_t qi = 0; qi < quests_.size(); ++qi) {
            auto& q = quests_[qi];
            if (!q.active()) continue;
            sweeping_ = static_cast<int>(qi);
            sweep_completions_.clear();
            for (auto& s : q.objectives) {
                if (!s.counting()) continue;
                const auto* o = catalog_->objective(s.id);
                if (!o || o->type != WorldObjectiveType::Custom || !o->criterion) continue;
                show_local(q, s, *o, fx);
                const auto passes = evaluate(q, *o->criterion);
                if (passes && *passes && o->completes_quest && !sweep_completions_.empty()) {
                    say_once(fmt::format("{} holds too, but {} completes {} in this sweep; it is not run (only one "
                                         "objective completes a quest, INFERRED)",
                                         o->name, sweep_completions_.front(), name_of(q.quest, 0)),
                             fx);
                    continue;
                }
                if (passes && *passes && succeed(q, s, "its rule holds", fx, 1)) any = true;
                if (!q.active()) break;
            }
            sweeping_ = -1;
            if (!sweep_completions_.empty() && q.active())
                complete_quest(q, sweep_completions_.front() + " completes it", fx, 1);
            sweep_completions_.clear();
        }
        if (!any) return;
    }
}

std::optional<bool> WorldQuestRun::evaluate(const QuestRun& q, const world::DialogueCriterion& c) const {
    WorldRequirement r;
    r.criteria.push_back(c);
    return evaluate(q, r);
}

std::optional<bool> WorldQuestRun::evaluate(const QuestRun& q, const WorldRequirement& r) const {
    std::vector<world::DialogueCriterion> criteria = r.criteria;
    for (auto& c : criteria) {
        if (c.kind == "LocalQuestVariable" || c.kind == "LocalVariable") {
            c.kind = "PlayerVariable";
            c.variable = std::string(kLocal) + c.variable;
        } else if (c.kind == "WorldVariable") {
            c.kind = "PlayerVariable";
            c.variable = std::string(kWorld) + c.variable;
        } else if (c.kind == "AreaMapVariable") {
            c.kind = "PlayerVariable";
            c.variable = std::string(kArea) + c.variable;
        } else if (c.kind == "ParticipantCount") {
            c.kind = "PlayerVariable";
            c.variable = std::string(kParticipants);
        }
    }
    world::DialogueContext context;
    context.player_variable = [&](std::string_view name) -> std::optional<int64_t> {
        if (name.starts_with(kLocal)) {
            const auto it = q.locals.find(name.substr(kLocal.size()));
            return it == q.locals.end() ? 0 : it->second;
        }
        if (name.starts_with(kWorld))
            return context_.world_variable ? context_.world_variable(name.substr(kWorld.size())) : 0;
        if (name.starts_with(kArea))
            return context_.area_variable ? context_.area_variable(name.substr(kArea.size())) : 0;
        if (name.starts_with(kParticipants)) {
            if (!context_.participants) return std::nullopt;
            return context_.participants();
        }
        return std::nullopt;
    };
    context.objective_state = [&](uint64_t quest, uint64_t objective, std::string_view query) -> std::optional<int64_t> {
        const QuestRun* in = quest ? this->quest(quest) : &q;
        if (!in) return 0;
        const auto* s = in->objective(objective);
        if (!s) return std::nullopt;
        if (query == "Active") return s->counting() ? 1 : 0;
        if (query == "Hidden") return s->hidden ? 1 : 0;
        if (query == "Completed") return s->completed ? 1 : 0;
        if (query == "Succeeded") return s->succeeded ? 1 : 0;
        if (query == "Failed") return s->failed ? 1 : 0;
        if (query == "Count" || query.empty()) return s->count;
        return std::nullopt;
    };
    context.quest_state = [&](uint64_t quest, std::string_view query) -> std::optional<int64_t> {
        const auto* in = this->quest(quest);
        if (query == "Active") return in && in->active() ? 1 : 0;
        if (query == "Completed") return in && in->status == QuestStatus::Completed ? 1 : 0;
        return std::nullopt;
    };
    return world::evaluate_requirements(criteria, r.tokens, context);
}

void WorldQuestRun::run_list(QuestRun& q, uint64_t owner, Trigger trigger, const std::vector<WorldAction>& list,
                             const ListContext& lc, WorldQuestEffects& fx, int depth) {
    if (list.empty()) return;
    if (depth > kMaxDepth) {
        say_once(fmt::format("{} {}: actions nested {} deep; stopped", name_of(q.quest, owner), trigger_key(trigger),
                             depth),
                 fx);
        return;
    }
    // The end lists of a quest run after it has ended; every other list stops when its quest ends under it.
    const bool end_list = !owner && (trigger == Trigger::Success || trigger == Trigger::Failure);
    const auto where = [&] { return fmt::format("{} {}", name_of(q.quest, owner), trigger_key(trigger)); };
    for (size_t i = 0; i < list.size(); ++i) {
        if (!end_list && !q.active()) {
            fx.said.push_back(fmt::format("{}: the quest ended; {} more actions not done", where(), list.size() - i));
            return;
        }
        const auto& a = list[i];
        if (a.condition) {
            if (a.condition->uses_not)
                say_once(fmt::format("{} {}: its rule has a NOT group, which the evaluator cannot answer "
                                     "(DESIGN.md 2.3.4)",
                                     where(), a.type_name),
                         fx);
            const auto passes = evaluate(q, *a.condition);
            if (!passes || !*passes) {
                if (trigger != Trigger::Tick)
                    fx.said.push_back(fmt::format("{} {} not done: its rule {} ({})", where(), a.type_name,
                                                  passes ? "does not pass" : "cannot be answered",
                                                  a.condition->description));
                continue;
            }
        }
        QuestRun* target = &q;
        if (a.quest && a.quest != q.quest) target = find_active(a.quest, a.sub_quest_scope);
        const auto objective_of = [&]() -> std::pair<const WorldObjective*, ObjectiveRun*> {
            if (!target || !a.objective) return {nullptr, nullptr};
            return {catalog_->objective(a.objective), target->objective(a.objective)};
        };
        switch (a.type) {
        case WorldActionType::ActivateObjective:
        case WorldActionType::RevealObjective:
        case WorldActionType::WakeObjective: {
            const auto [o, s] = objective_of();
            if (!o || !s) {
                fx.said.push_back(fmt::format("{} {} {}: not running here", where(), a.type_name, id_text(a.objective)));
                break;
            }
            if (left_out(target->quest, a.objective)) break;  // Harbinger H0: not done, said once a run by the runtime
            if (a.type == WorldActionType::ActivateObjective) activate(*target, *s, *o, false, fx, depth + 1);
            else if (a.type == WorldActionType::RevealObjective) {
                if (s->hidden) fx.said.push_back(o->name + " is revealed");
                s->hidden = false;
                fx.changed.insert(target->quest);
            } else {
                s->awake = true;
                fx.changed.insert(target->quest);
            }
            break;
        }
        case WorldActionType::ActivateSpawns:
        case WorldActionType::DeactivateSpawns: {
            const auto kind = a.type == WorldActionType::ActivateSpawns ? SpawnOp::Kind::Activate
                                                                        : SpawnOp::Kind::Deactivate;
            for (size_t j = 0; j < a.spawns.size(); ++j)
                fx.spawns.push_back({kind, q.quest, owner, std::string(trigger_key(trigger)), static_cast<int>(i),
                                     static_cast<int>(j), a.spawns[j].set});
            if (a.spawns.empty()) {
                if (a.type == WorldActionType::DeactivateSpawns && owner != 0) {
                    // Legacy V2-converted *_QuestSpawn/*_StageSpawn objectives encode "retire what this objective
                    // stood" as DeactivateSpawns with an empty spawns list (#1798).
                    fx.spawns.push_back({SpawnOp::Kind::OwnerEnded, q.quest, owner});
                    fx.spawns.push_back({SpawnOp::Kind::RetireOwner, q.quest, owner});
                } else {
                    fx.said.push_back(where() + " " + a.type_name + " names no population set");
                }
            }
            break;
        }
        case WorldActionType::CompleteQuest:
            if (target) complete_quest(*target, where() + " CompleteQuest", fx, depth + 1);
            break;
        case WorldActionType::FailQuest:
            if (target) fail_quest(*target, where() + " FailQuest", fx, depth + 1);
            break;
        case WorldActionType::Toast:
            if (lc.quiet) {
                fx.said.push_back(fmt::format("{} Toast \"{}\" not sent: the on_start of an objective awake at its "
                                              "quest's start (DESIGN.md 2.3.11)",
                                              where(), a.toast));
                break;
            }
            fx.toasts.push_back({a.toast, lc.who});
            fx.said.push_back(fmt::format("{} Toast \"{}\"{}", where(), a.toast, lc.who.empty() ? "" : " to " + lc.who));
            break;
        case WorldActionType::IncrementQuestVariable:
        case WorldActionType::SetQuestVariable: {
            if (!target) {
                fx.said.push_back(fmt::format("{} {} {}: the quest is not running", where(), a.type_name, a.variable));
                break;
            }
            auto it = target->locals.find(a.variable);
            if (it == target->locals.end()) it = target->locals.emplace(a.variable, 0).first;
            if (a.type == WorldActionType::IncrementQuestVariable) it->second += a.value;
            else it->second = a.value;
            fx.changed.insert(target->quest);
            fx.said.push_back(fmt::format("{} {} {} = {}", where(), a.type_name, it->first, it->second));
            break;
        }
        case WorldActionType::SetWorldVariable:
            if (context_.set_world_variable) context_.set_world_variable(a.variable, a.value);
            fx.world_variables.push_back({a.variable, a.value});
            fx.said.push_back(fmt::format("{} SetWorldVariable {} = {}", where(), a.variable, a.value));
            break;
        case WorldActionType::SetAreaMapVariable:
            if (context_.set_area_variable) context_.set_area_variable(a.variable, a.value);
            fx.area_variables.push_back({a.variable, a.value});
            fx.said.push_back(fmt::format("{} SetAreaMapVariable {} = {} (the run's level zone)", where(), a.variable,
                                          a.value));
            break;
        case WorldActionType::ApplyEffect:
        case WorldActionType::RemoveEffect: {
            if (!a.effect || !a.effect->id) {
                say_once(fmt::format("{} {} names no effect; skipped", where(), a.type_name), fx);
                break;
            }
            GrantOp op;
            op.kind = a.type == WorldActionType::ApplyEffect ? GrantOp::Kind::ApplyEffect : GrantOp::Kind::RemoveEffect;
            op.who = lc.who;
            op.effect = *a.effect;
            op.quest_index = static_cast<size_t>(index_of(q));
            op.objective = owner;
            fx.grants.push_back(std::move(op));
            fx.said.push_back(fmt::format("{} {} {} ({}){}", where(), a.type_name, a.effect->name, a.effect->context,
                                          lc.who.empty() ? "" : " for " + lc.who));
            break;
        }
        case WorldActionType::SetAlignment: {
            if (a.alignments.empty()) {
                say_once(fmt::format("{} SetAlignment names no alignment; skipped", where()), fx);
                break;
            }
            GrantOp op;
            op.kind = GrantOp::Kind::SetAlignment;
            op.who = lc.who;
            op.alignments = a.alignments;
            op.groups = a.groups;
            op.quest_index = static_cast<size_t>(index_of(q));
            op.objective = owner;
            fx.grants.push_back(std::move(op));
            std::string ids;
            for (const auto id : a.alignments) ids += (ids.empty() ? "" : ", ") + id_text(id);
            fx.said.push_back(fmt::format("{} SetAlignment {}{}", where(), ids, lc.who.empty() ? "" : " for " + lc.who));
            break;
        }
        case WorldActionType::HideObjective:
        case WorldActionType::SucceedObjective:
        case WorldActionType::FailObjective:
        case WorldActionType::ResetObjective:
        case WorldActionType::DeactivateObjective: {
            const auto [o, s] = objective_of();
            if (!o || !s) {
                fx.said.push_back(fmt::format("{} {} {}: not running here", where(), a.type_name, id_text(a.objective)));
                break;
            }
            if (left_out(target->quest, a.objective)) break;  // Harbinger H0: not done, said once a run by the runtime
            if (a.type == WorldActionType::HideObjective) {
                if (!s->hidden) fx.said.push_back(o->name + " is hidden");
                s->hidden = true;
                fx.changed.insert(target->quest);
            } else if (a.type == WorldActionType::SucceedObjective || a.type == WorldActionType::FailObjective) {
                if (s->done()) {
                    fx.said.push_back(fmt::format("{} {} {}: it has ended already", where(), a.type_name, o->name));
                    break;
                }
                const auto why = where() + " " + a.type_name;
                if (a.type == WorldActionType::SucceedObjective) succeed(*target, *s, why, fx, depth + 1);
                else fail_objective(*target, *s, why, fx, depth + 1);
            } else if (a.type == WorldActionType::ResetObjective) {
                reset_objective(*target, *s, *o, a.rerun_on_start, fx, depth + 1);
            } else {
                deactivate_objective(*target, *s, *o, fx);
            }
            break;
        }
        case WorldActionType::CloneCount: {
            auto* mine = owner ? q.objective(owner) : nullptr;
            const auto* mine_o = owner ? catalog_->objective(owner) : nullptr;
            const auto [o, s] = objective_of();
            if (!mine || !mine_o || !o || !s) {
                say_once(fmt::format("{} CloneCount {}: no objective of its own or none to copy", where(),
                                     id_text(a.objective)),
                         fx);
                break;
            }
            if (!mine->counting()) break;
            const uint32_t need = std::max<uint32_t>(1, mine_o->count);
            const uint32_t value = std::min(need, s->count);
            if (value == mine->count) break;
            mine->count = value;
            fx.changed.insert(q.quest);
            fx.said.push_back(fmt::format("{} {}/{} (CloneCount of {})", mine_o->name, value, need, o->name));
            if (value >= need) succeed(q, *mine, fmt::format("its count of {} is met", need), fx, depth + 1);
            break;
        }
        case WorldActionType::None:  // the editor's empty slot: nothing to do
            break;
        case WorldActionType::ExecuteNPCBlueprintFunction:
            // Harbinger H3a: handed to the runtime in order, with the time it ran (a timer's own inside an advance).
            if (!a.npc_function || a.npc_function->command.empty()) {
                say_once(fmt::format("{} ExecuteNPCBlueprintFunction names no command; skipped", where()), fx);
                break;
            }
            fx.npc_functions.push_back({a.npc_function->command, a.npc_function->pop_filter, where(), now_});
            break;
        default:
            say_once(fmt::format("{} is not built; skipped (first in {})", a.type_name, where()), fx);
            break;
        }
    }
}

// ---- save and restore --------------------------------------------------------------------------------------------------

Json WorldQuestRun::save(double offset) const {
    Json out;
    out["root"] = id_text(root_);
    out["next_tick"] = next_tick_ + offset;
    out["now"] = now_ + offset;
    Json quests = Json::array();
    for (const auto& q : quests_) {
        Json row;
        row["quest"] = id_text(q.quest);
        row["guid"] = q.guid.text();
        row["status"] = quest_status_name(q.status);
        row["started_at"] = q.started_at + offset;
        row["ended_at"] = time_json(q.ended_at, offset);
        if (q.stage()) {
            row["parent"] = q.parent;
            row["via"] = id_text(q.via);
        }
        Json locals = Json::object();
        for (const auto& [name, value] : q.locals) locals[name] = value;
        row["locals"] = locals;
        Json objectives = Json::array();
        for (const auto& s : q.objectives)
            objectives.push_back({{"id", id_text(s.id)},
                                  {"guid", s.guid.text()},
                                  {"awake", s.awake},
                                  {"active", s.active},
                                  {"hidden", s.hidden},
                                  {"completed", s.completed},
                                  {"succeeded", s.succeeded},
                                  {"failed", s.failed},
                                  {"started", s.started},
                                  {"count", s.count},
                                  {"started_at", time_json(s.started_at, offset)},
                                  {"ended_at", time_json(s.ended_at, offset)}});
        row["objectives"] = objectives;
        quests.push_back(row);
    }
    out["quests"] = quests;
    return out;
}

WorldQuestRun WorldQuestRun::restore(const WorldEventCatalog& catalog, const Json& saved, double offset,
                                     WorldQuestContext context) {
    WorldQuestRun run(catalog, record_id(saved.at("root")), std::move(context));
    run.next_tick_ = saved.at("next_tick").get<double>() - offset;
    run.now_ = saved.value("now", saved.at("next_tick").get<double>() - 1) - offset;
    for (const auto& row : saved.at("quests")) {
        QuestRun q;
        q.quest = record_id(row.at("quest"));
        if (!catalog.quest(q.quest)) throw std::runtime_error("the saved run names quest " + id_text(q.quest) + ", not in the catalog");
        q.guid = EventGuid::from_text(row.at("guid").get<std::string>());
        q.status = status_of(row.at("status").get<std::string>());
        q.started_at = row.at("started_at").get<double>() - offset;
        q.ended_at = time_of(row.at("ended_at"), offset);
        q.parent = row.value("parent", -1);
        if (const auto via = row.find("via"); via != row.end() && via->is_string()) q.via = record_id(*via);
        if (q.parent >= static_cast<int>(run.quests_.size()))
            throw std::runtime_error("the saved run names a stage's parent after the stage");
        for (const auto& [name, value] : row.at("locals").items()) q.locals[name] = value.get<int64_t>();
        for (const auto& o : row.at("objectives")) {
            ObjectiveRun s;
            s.id = record_id(o.at("id"));
            s.guid = EventGuid::from_text(o.at("guid").get<std::string>());
            s.awake = o.at("awake").get<bool>();
            s.active = o.at("active").get<bool>();
            s.hidden = o.at("hidden").get<bool>();
            s.completed = o.at("completed").get<bool>();
            s.succeeded = o.at("succeeded").get<bool>();
            s.failed = o.at("failed").get<bool>();
            s.started = o.at("started").get<bool>();
            s.count = o.at("count").get<uint32_t>();
            s.started_at = time_of(o.at("started_at"), offset);
            s.ended_at = time_of(o.at("ended_at"), offset);
            q.objectives.push_back(s);
        }
        run.quests_.push_back(std::move(q));
    }
    if (run.quests_.empty() || run.quests_.front().quest != run.root_)
        throw std::runtime_error("the saved run does not start with its root quest");
    return run;
}

}  // namespace aoc::dynamic_events
