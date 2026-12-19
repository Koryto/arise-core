#include "features/dynamic_events/runtime/event_runtime.h"

#include "features/dynamic_events/harbinger/harbinger_rules.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <set>

#include <fmt/format.h>

namespace aoc::dynamic_events {

namespace {

RunOutcome outcome_of(QuestStatus status) {
    switch (status) {
    case QuestStatus::Completed: return RunOutcome::Completed;
    case QuestStatus::Failed: return RunOutcome::Failed;
    case QuestStatus::Expired:
    case QuestStatus::Active: return RunOutcome::Expired;
    }
    return RunOutcome::Expired;
}

/// M4c: Combatant's record (design/character-relationships.json), for `info`'s count of what a run gives; the relay
/// asks the design data by name for what it carries.
constexpr uint64_t kCombatantAlignment = 0x5429e458e6930008ULL;

/// How a run ended, for its end line and EventRun::won: the stage it ended through -- a stage that completed as the
/// root ended (the innermost: the latest started), else the stage the root's end stopped -- and whether it was won.
/// About a dozen trees route their own timeout or failure into CompleteQuest (Angry Harvest #2's "Failed" stage,
/// Deathroll Pond's EndFail, Firebrand's kill timer's on_failure): data-faithful, so the outcome stays "completed" and
/// the toast Completed, but such a run is counted lost. Lost: it failed or expired, or it completed through a stage whose
/// title row names a failure (WorldQuest::outcome) or by a path whose names say "fail" -- the stage's name or title, or
/// why it or the root ended (an objective's name, an on_failure list); one whose path says "reset" (a cooldown's end) is
/// not won either. INFERRED from the names: a log and stats flag, nothing the run does depends on it.
struct Ending {
    std::string text;
    bool won = false;
};

Ending ending_of(const WorldEventCatalog& catalog, const WorldQuestRun& run, RunOutcome outcome) {
    const auto& root = run.root();
    const QuestRun* through = nullptr;
    for (const auto& q : run.quests()) {
        if (!q.stage() || q.ended_at != root.ended_at) continue;
        const bool done = q.status == QuestStatus::Completed, best_done = through && through->status == QuestStatus::Completed;
        if (!through || (done && !best_done) || (done == best_done && q.started_at >= through->started_at)) through = &q;
    }
    const auto says = [](std::string_view text, std::string_view word) {
        std::string lower(text);
        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return lower.find(word) != std::string::npos;
    };
    const auto* stage = through ? catalog.quest(through->quest) : nullptr;
    const auto path_says = [&](std::string_view word) {
        return says(root.end_why, word) ||
               (stage && (says(stage->name, word) || says(stage->title, word) || says(through->end_why, word)));
    };
    const bool lost = outcome != RunOutcome::Completed || path_says("fail") ||
                      (stage && stage->outcome == WorldQuest::Outcome::Failure);
    // The cooldown's end (The Loam Kings' Stage4_Reset completes the root after 21300 s): no win either.
    const bool reset = !lost && path_says("reset");
    Ending out;
    out.won = !lost && !reset;
    out.text = lost ? "lost" : reset ? "reset, not won" : "won";
    if (stage)
        out.text += fmt::format(" through its stage \"{}\" ({}, {}: {})", stage->title, stage->name,
                                quest_status_name(through->status), through->end_why);
    if (!root.end_why.empty()) out.text += fmt::format("; the run: {}", root.end_why);
    return out;
}

const char* outcome_name(RunOutcome outcome) {
    switch (outcome) {
    case RunOutcome::Completed: return "completed";
    case RunOutcome::Failed: return "failed";
    case RunOutcome::Expired: return "expired";
    case RunOutcome::Closed: return "closed";
    }
    return "ended";
}

bool fx_empty(const WorldQuestEffects& fx) {
    return fx.spawns.empty() && fx.toasts.empty() && fx.changed.empty() && fx.world_variables.empty() &&
           fx.started.empty() && fx.ended.empty() && fx.said.empty() && fx.reward_stages.empty() && !fx.root_ended &&
           fx.grants.empty() && fx.area_variables.empty() && fx.npc_functions.empty();
}

/// The dice of a quest instance's reward roll: the runtime's seed, the run, the quest and its instance guid (fresh from
/// the server each run, so two runs of one event roll apart; the tests' fake guids make it repeatable).
uint64_t reward_seed(uint64_t seed, uint64_t run, uint64_t quest, size_t index, const EventGuid& guid) {
    uint64_t z = seed ^ (run * 0x9E3779B97F4A7C15ULL) ^ (quest * 0xC2B2AE3D27D4EB4FULL) ^ index ^
                 ((static_cast<uint64_t>(guid.a) << 32 | guid.b) * 0xD1B54A32D192ED03ULL) ^
                 (static_cast<uint64_t>(guid.c) << 32 | guid.d);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

std::string by_text(std::string_view by) { return by.empty() ? std::string() : " by " + std::string(by); }

/// The run of an event actor id (`wevt-<run>-<slot>#<n>`), or nothing.
std::optional<uint64_t> run_of_actor_id(std::string_view actor_id) {
    if (!is_event_actor(actor_id)) return std::nullopt;
    actor_id.remove_prefix(kEventActorPrefix.size());
    uint64_t run = 0;
    size_t digits = 0;
    for (; digits < actor_id.size() && actor_id[digits] >= '0' && actor_id[digits] <= '9'; ++digits)
        run = run * 10 + static_cast<uint64_t>(actor_id[digits] - '0');
    if (!digits || digits >= actor_id.size() || actor_id[digits] != '-') return std::nullopt;
    return run;
}

/// The answer of a schedule command while the runtime is off (integration review F2).
constexpr const char* kRuntimeOff =
    "The world-event runtime is off (config/world-events.json enabled false): nothing changed.";

/// `!worldevent info`'s respawn rule: "Refill 60 +/- 15 s", "none", or "Refill 0 s, stands once".
std::string respawn_text(const EventRespawn& r) {
    if (r.rule == EventRespawn::Rule::NoRespawn) return "none";
    const char* rule = r.rule == EventRespawn::Rule::Refill ? "Refill" : "AllDead";
    if (!r.respawns()) return fmt::format("{} 0 s, stands once", rule);
    if (r.variance_s > 0) return fmt::format("{} {:g} +/- {:g} s", rule, r.s, r.variance_s);
    return fmt::format("{} {:g} s", rule, r.s);
}

/// A refusal's reason with its numbers taken out: "it cools down for 694 s more" and "... 94 s more" are one reason, said
/// once by the schedule (runtime review L1).
std::string reason_of(std::string_view message) {
    std::string out;
    for (const char c : message) {
        if (!std::isdigit(static_cast<unsigned char>(c))) out += c;
        else if (out.empty() || out.back() != '#') out += '#';
    }
    return out;
}

/// "a x17" or "a x2, b x1".
const char* deed_name(WorldObjectiveType type) {
    switch (type) {
    case WorldObjectiveType::TurnIn: return "turns in";
    case WorldObjectiveType::UseAbility: return "uses ability";
    case WorldObjectiveType::Dialogue: return "speaks with";
    case WorldObjectiveType::Gather: return "gathers";
    default: return "does";
    }
}

std::string counted(const std::map<std::string, size_t>& counts) {
    std::string out;
    for (const auto& [text, n] : counts) out += fmt::format("{}{} x{}", out.empty() ? "" : ", ", text, n);
    return out.empty() ? "none" : out;
}

/// Harbinger H0: the core-only approximation, said at a start and at a resume.
std::string harbinger_core_line(const WorldQuest& root) {
    return fmt::format("Approximation: only its core runs here (Harbinger H0) -- root objectives 35, 36, 38 and 56-62 "
                       "and the stages they start; its other {} root objectives (the corruption spread: its tick, the "
                       "tendrils, the A1-C4 sieges and their forward bases) are never activated, and its data's lists "
                       "that name one do nothing",
                       root.objectives.size() - harbinger::core_objectives().size());
}

/// Harbinger H0b: the population filter's rule, said once a run the first time it leaves a set or an entry out (the
/// plan's logging rule: every approximation once a run).
std::string filter_line() {
    return "Approximation: a set or entry with a population filter (t124) that names zones of influence stands only "
           "where its placement's place lies in one of them (the zone's extents hold the place's origin: INFERRED, "
           "Harbinger H0b); the filter's other conditions are not judged here";
}

/// The participants count moved (a join, a leave, a disconnect): every member but `except` (a joiner, sent the whole
/// quest by its join) gets the tracker again, so field 2's ActiveParticipantsCount is the run's count for all of them,
/// not the one each was sent at their own join (#1161). Field 2 goes again only where its shape changed
/// (EventQuestWire::tracker_shape holds the count), field 4 as on a kill. A hidden run has no tracker; a pending stage
/// flush carries the count with it.
void send_count(EventMembership& membership, IDynamicEventSink& sink, const EventRun& run, const std::string& except) {
    if (run.hidden || run.flush_at) return;
    for (const auto& key : membership.members(run.id)) {
        if (key == except) continue;
        auto sent = membership.sent(run.id, key);
        sink.progressed(key, run, sent);
        membership.remember_sent(run.id, key, std::move(sent));
    }
}

}  // namespace

EventRuntime::EventRuntime(const WorldEventCatalog& catalog, WorldEventConfig config, IDynamicEventSink& sink,
                           Options options)
    : catalog_(&catalog),
      config_(std::move(config)),
      sink_(sink),
      options_(std::move(options)),
      sets_(options_.populations_dir),
      book_(options_.seed, config_.corpse_s),
      schedule_(config_.schedule) {
    book_.set_gate([this] { return sink_.stand_refusal(); });
    if (!options_.state_path.empty()) state_file_.emplace(options_.state_path);
    reward_inputs_.tables = &catalog_->reward_tables();
    reward_inputs_.node_xp = config_.reward_node_xp;
}

// ---- naming ------------------------------------------------------------------------------------------------------------

const WorldEvent* EventRuntime::resolve(std::string_view name, Result& result) const {
    if (const auto* exact = catalog_->event(name)) return exact;
    // Harbinger H0: `harbinger` is the Master (named() finds the six Harbinger events in it).
    if (harbinger::names_master(name))
        if (const auto* master = catalog_->event(harbinger::kMaster)) return master;
    const auto found = catalog_->named(name);
    if (found.size() == 1) return found.front();
    if (found.empty()) {
        result.message = fmt::format("No world event is named \"{}\".", name);
        return nullptr;
    }
    std::string names;
    for (size_t i = 0; i < found.size() && i < 8; ++i) names += (i ? ", " : "") + found[i]->name;
    if (found.size() > 8) names += fmt::format(" and {} more", found.size() - 8);
    result.message = fmt::format("\"{}\" names {} events: {}. Name one.", name, found.size(), names);
    return nullptr;
}

bool EventRuntime::zoned(const WorldEvent& event) const {
    const auto* quest = catalog_->quest(event.quest);
    if (!quest || !quest->activation) return false;
    return std::any_of(quest->activation->criteria.begin(), quest->activation->criteria.end(),
                       [](const world::DialogueCriterion& c) { return c.kind == "AreaMapVariable"; });
}

uint64_t EventRuntime::place_of(const WorldEvent& event, const WorldSlot* slot) const {
    if (harbinger::is_master(event)) return 0;
    if (zoned(event)) return slot ? slot->area_level_zone : 0;
    return slot ? slot->location : event.place;
}

uint64_t EventRuntime::place_of_slot(const WorldEvent& event, std::string_view key) const {
    return place_of(event, catalog_->slot(key));
}

EventRun* EventRuntime::live(const WorldEvent& event, uint64_t place) {
    for (auto& [id, run] : runs_)
        if (run->event == &event && run->place == place) return run.get();
    return nullptr;
}

std::string EventRuntime::place_key(const WorldEvent& event, std::string_view slot) const {
    const auto place = place_of_slot(event, slot);
    return place ? fmt::format("{}@{}", event.name, id_text(place)) : event.name;
}

EventRun* EventRuntime::named_run(std::string_view name, Result& result) {
    // A run number names that run (M4c: Lawless PvP runs once per level zone, so its name may name several).
    if (!name.empty() && std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        uint64_t id = 0;
        std::from_chars(name.data(), name.data() + name.size(), id);
        if (const auto it = runs_.find(id); it != runs_.end()) return it->second.get();
        result.message = fmt::format("No run {} is live.", name);
        return nullptr;
    }
    const auto* event = resolve(name, result);
    if (!event) return nullptr;
    std::vector<EventRun*> found;
    for (auto& [id, run] : runs_)
        if (run->event == event) found.push_back(run.get());
    if (found.empty()) {
        result.message = event->name + " is not running.";
        return nullptr;
    }
    if (found.size() > 1) {
        std::string runs;
        for (const auto* r : found)
            runs += fmt::format("{}{} at {}", runs.empty() ? "" : ", ", r->id,
                                r->location ? (r->location->display.empty() ? r->location->name : r->location->display)
                                            : r->slot_key);
        result.message = fmt::format("{} has {} live runs ({}): name one by its run number.", event->name, found.size(),
                                     runs);
        return nullptr;
    }
    return found.front();
}

const EventRun* EventRuntime::live_run_of(std::string_view event_name) const {
    for (const auto& [id, run] : runs_)
        if (same_name(run->event->name, event_name)) return run.get();
    return nullptr;
}

const EventRun* EventRuntime::run_doubled_by(std::string_view region,
                                             const std::vector<std::pair<double, double>>& points) const {
    const auto lower = [](std::string_view text) {
        std::string out(text);
        for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const auto where = lower(region);
    for (const auto& [id, run] : runs_) {
        if (run->hidden) continue;
        if (where.find(lower(run->event->name)) != std::string::npos) return run.get();
        const auto* area = membership_.area(id);
        if (!area || area->kind == EventArea::Kind::Everyone) continue;
        for (const auto& [x, y] : points)
            if (area->inside(x, y)) return run.get();
    }
    return nullptr;
}

const EventRun* EventRuntime::run(uint64_t id) const {
    const auto it = runs_.find(id);
    return it == runs_.end() ? nullptr : it->second.get();
}

std::vector<const EventRun*> EventRuntime::live_runs() const {
    std::vector<const EventRun*> out;
    for (const auto& [id, run] : runs_) out.push_back(run.get());
    return out;
}

// ---- variables ---------------------------------------------------------------------------------------------------------

int64_t EventRuntime::world_variable(std::string_view name) const {
    const auto it = world_variables_.find(name);
    return it == world_variables_.end() ? 0 : it->second;
}

void EventRuntime::set_world_variable(std::string_view name, int64_t value, std::string_view by) {
    auto it = world_variables_.find(name);
    if (it == world_variables_.end()) it = world_variables_.emplace(std::string(name), 0).first;
    it->second = value;
    dirty_ = true;
    say(nullptr, fmt::format("world variable {} = {}{}", it->first, value, by_text(by)));
}

std::optional<double> EventRuntime::not_before_wall(uint64_t quest) const {
    const auto it = not_before_.find(quest);
    if (it == not_before_.end()) return std::nullopt;
    return it->second;
}

std::optional<double> EventRuntime::not_before_wall(uint64_t quest, uint64_t zone) const {
    auto out = not_before_wall(quest);
    if (const auto it = zone_not_before_.find({quest, zone}); it != zone_not_before_.end())
        out = std::max(out.value_or(it->second), it->second);
    return out;
}

std::optional<double> EventRuntime::not_before_for(const WorldEvent& event, uint64_t zone) const {
    return zoned(event) ? not_before_wall(event.quest, zone) : not_before_wall(event.quest);
}

int64_t EventRuntime::area_variable(uint64_t zone, std::string_view name) const {
    const auto vars = area_variables_.find(zone);
    if (vars == area_variables_.end()) return 0;
    const auto it = vars->second.find(name);
    return it == vars->second.end() ? 0 : it->second;
}

std::optional<bool> EventRuntime::activation_holds(const WorldQuest& quest, uint64_t zone) const {
    if (!quest.activation) return true;
    auto criteria = quest.activation->criteria;
    for (auto& c : criteria)
        if (c.kind == "WorldVariable") {
            c.kind = "PlayerVariable";
            c.variable = "world:" + c.variable;
        } else if (c.kind == "AreaMapVariable") {
            // M4c: the place's level zone's (TargetAreaMapType LevelZone on all seven criteria: PROVEN).
            c.kind = "PlayerVariable";
            c.variable = "area:" + c.variable;
        }
    world::DialogueContext context;
    context.player_variable = [this, zone](std::string_view name) -> std::optional<int64_t> {
        if (name.starts_with("world:")) return world_variable(name.substr(6));
        if (name.starts_with("area:")) return area_variable(zone, name.substr(5));
        return std::nullopt;
    };
    return world::evaluate_requirements(criteria, quest.activation->tokens, context);
}

WorldQuestContext EventRuntime::context_for(uint64_t run, std::string_view event, uint64_t zone) {
    WorldQuestContext context;
    context.world_variable = [this](std::string_view name) { return world_variable(name); };
    context.set_world_variable = [this](std::string_view name, int64_t value) {
        auto it = world_variables_.find(name);
        if (it == world_variables_.end()) it = world_variables_.emplace(std::string(name), 0).first;
        it->second = value;
        dirty_ = true;
    };
    // M4c: the run's level zone's variables, in memory only (a restart closes the run that set them, and nothing else
    // would set them back).
    context.area_variable = [this, zone](std::string_view name) { return area_variable(zone, name); };
    context.set_area_variable = [this, zone, run](std::string_view name, int64_t value) {
        auto& vars = area_variables_[zone];
        auto it = vars.find(name);
        if (it == vars.end()) it = vars.emplace(std::string(name), 0).first;
        it->second = value;
        if (const auto r = runs_.find(run); r != runs_.end()) r->second->area_set.emplace(name);
    };
    context.participants = [this, run] { return static_cast<int64_t>(membership_.count(run)); };
    context.new_guid = [this] { return sink_.new_guid(); };
    context.enforce_quest_timeout = config_.enforces_stage_timeout(event);
    // Harbinger H0: the Master's root runs its 10 core objectives; the other 52 (the spread) are left out.
    if (const auto* e = catalog_->event(event); e && harbinger::is_master(*e))
        context.left_out = [root = e->quest](uint64_t quest, uint64_t objective) {
            return quest == root && !harbinger::core_objective(objective);
        };
    return context;
}

void EventRuntime::say(const EventRun* run, const std::string& line) {
    if (run) sink_.log(fmt::format("[worldevent {} run {}] {}", run->event->name, run->id, line));
    else sink_.log("[worldevent] " + line);
}

EventRuntime::TrackerArea EventRuntime::tracker_area(const WorldEvent& event, const WorldSlot* slot,
                                                     const WorldEventSets* sets, const Vec3& centre,
                                                     const EventArea& place_area) const {
    TrackerArea out;
    if (event.trackers.empty()) return out;
    // The legacy event's origin was the spawn locale its location chose (t113 SpawnLocaleTagFilter: a socket), and its
    // trackers' LocationOffset is from there: the run's first placement anchored at a socket or a t361 group, else
    // the place's point (INFERRED). Mushroom River's box holds its 13 creatures from its socket, none from the place's
    // point 192 m off.
    Vec3 origin = centre;
    std::string from = "the place's point";
    const auto here = [&](const EventSetPlacement& p) { return sets && (!slot || p.slot == slot->key); };
    if (sets)
        for (const auto& p : sets->placements())
            if (here(p) && p.anchor_at && (p.anchor_socket || p.anchor_group)) {
                origin = *p.anchor_at;
                from = p.anchor_socket ? "its spawn socket" : "its t361 group";
                break;
            }
    auto area = EventArea::of_trackers(event.trackers, origin);
    // With the marker circle field 2 draws (the slot's radius about the place's point, #1158): a player inside the
    // zone the map shows takes part, as before; the trackers replace the place's extents (Mushroom Moor's 916 m box).
    // Skla'Risha's tracker is a 12 m sphere about her, Clay Chamber's 30 m: alone they would leave out a player fighting
    // a few steps off (INFERRED).
    if (area.kind == EventArea::Kind::Shapes && place_area.kind != EventArea::Kind::Everyone)
        area.shapes.push_back({false, place_area.cx, place_area.cy, place_area.radius_cm, 0, 0, 0});
    std::string shapes;
    for (const auto& t : event.trackers)
        shapes += fmt::format("{}{} {}", shapes.empty() ? "" : ", ", t.name,
                              t.type == "BoxArea"
                                  ? fmt::format("box {:.0f} x {:.0f} m yaw {:g}", t.extents_cm.x / 50, t.extents_cm.y / 50,
                                                t.yaw_deg)
                              : t.type == "Boundless" ? std::string("boundless")
                                                      : fmt::format("{} r {:.0f} m", t.type, t.radius_cm / 100));
    // It must hold at least as many of the creatures the run stands at this slot as the place's area does: only
    // members get kill credit, and a tracker that leaves out more of the event's own creatures than the place does
    // cannot be what retail sized its run by (KaBloom's 40 m sphere holds 19 of its 31, the place all; the Clay
    // Chamber's 30 m 2 of 8). Iguana Steaks' 400 m sphere holds 17 of 18 (one stands 416 m out), the place 5.
    size_t creatures = 0, outside = 0, outside_place = 0;
    if (sets && area.kind == EventArea::Kind::Shapes)
        for (const auto& p : sets->placements()) {
            if (!here(p)) continue;
            const auto* set = sets->set(p.set);
            for (const auto& e : p.entries) {
                const auto* entry = set ? set->entry(e.key) : nullptr;
                if (!entry || entry->object() ||
                    std::none_of(entry->classes.begin(), entry->classes.end(),
                                 [](const EventSetClass& c) { return c.blueprint; }))
                    continue;
                ++creatures;
                outside += !area.inside(e.at_cm.x, e.at_cm.y);
                outside_place += !place_area.inside(e.at_cm.x, e.at_cm.y);
            }
        }
    if (outside > outside_place) {
        out.line = fmt::format("its legacy EventTracker ({}: {}) at {} with its marker circle holds {} of the {} creatures it "
                           "stands, the "
                               "place's area {}: the place's area is kept (approximation legacy_event_tracker not taken)",
                               event.tracker_def, shapes, from, creatures - outside, creatures, creatures - outside_place);
        return out;
    }
    out.area = area;
    out.line = fmt::format("Approximation: its area is its legacy EventTracker ({}: {}{}) at {} with its {:.0f} m marker "
                           "circle, holding {} of the {} "
                           "creatures it stands (the place's area {}) -- legacy_event_tracker, INFERRED: retail sized the "
                           "run's volume server-side",
                           event.tracker_def, shapes,
                           area.kind == EventArea::Kind::Everyone ? "; boundless: no area limit" : "", from,
                           place_area.radius_cm / 100, creatures - outside, creatures, creatures - outside_place);
    return out;
}

// ---- start and stop ----------------------------------------------------------------------------------------------------

EventRuntime::Result EventRuntime::start(std::string_view name, const StartOptions& options) {
    Result result;
    const auto* event = resolve(name, result);
    if (!event) return result;
    const auto refuse = [&](std::string why) {
        result.message = fmt::format("{} not started: {}", event->name, why);
        if (!options.scheduled) say(nullptr, result.message + by_text(options.by));
        return result;
    };
    const auto mode = config_.mode(event->name);
    if (!config_.enabled) return refuse("the world-event runtime is off (config/world-events.json enabled false)");
    if (mode == "off") return refuse("its mode is off (config/world-events.json)");
    if (!world_bosses_on_ && is_world_boss_event(event->name)) return refuse("world bosses are off: live rate world_bosses 0");
    if (schedule_ == "off" && mode != "housekeeping")
        return refuse("the schedule is off, and GM starts with it (config/world-events.json schedule)");
    // Harbinger H0 (the owner's decisions of 2026-11-13): a GM starts the Master in the region it names, at that
    // region's slot; it stands at the region's Void Gate, so `here` does not move it. A place number names the region
    // of that slot (PLAN-FINAL section 3: 1 JUN, 2 SAN, 3 TUR, the slots' order in the data).
    const bool master = harbinger::is_master(*event);
    const harbinger::Region* region = nullptr;
    int region_place = 0;
    if (!options.region.empty()) {
        if (!master)
            return refuse(fmt::format("\"{}\" names a Harbinger region, and {} is not the Harbinger", options.region,
                                      event->name));
        region = harbinger::region_of_word(options.region);
        if (!region)
            return refuse(fmt::format("\"{}\" is no Harbinger region: name {}", options.region,
                                      harbinger::region_choices()));
        if (!harbinger::region_slot(*catalog_, *event, *region, &region_place))
            return refuse(fmt::format("it has no slot at the Harbinger place of {} ({})", region->name, region->code));
    }
    if (master && !options.scheduled) {
        if (options.here)
            return refuse("it stands at its region's Void Gate, so `here` does not move it; name its region: " +
                          harbinger::region_choices());
        if (options.place) {
            std::string numbers;  // "1 JUN, 2 SAN, 3 TUR"
            for (size_t i = 0; i < event->slots.size(); ++i) {
                const auto* s = catalog_->slot(event->slots[i]);
                const auto* r = s ? harbinger::region_of_location(s->location) : nullptr;
                numbers += fmt::format("{}{} {}", i ? ", " : "", i + 1, r ? r->code : std::string_view("?"));
            }
            const auto* numbered = options.place >= 1 && options.place <= static_cast<int>(event->slots.size())
                                       ? catalog_->slot(event->slots[static_cast<size_t>(options.place - 1)])
                                       : nullptr;
            const auto* by_number = numbered ? harbinger::region_of_location(numbered->location) : nullptr;
            if (!by_number)
                return refuse(fmt::format("{} is not one of its places ({}); or name its region: {}", options.place,
                                          numbers, harbinger::region_choices()));
            if (region && region != by_number)
                return refuse(fmt::format("place {} is {} ({}), not {} ({}): name one region", options.place,
                                          by_number->name, by_number->code, region->name, region->code));
            region = by_number;
            region_place = options.place;
        }
        if (!region)
            return refuse("name its region -- !worldevent start harbinger jun | san | tur (or its place number, 1 | 2 "
                          "| 3): " +
                          harbinger::region_choices() + "; nothing started");
    }
    // Its place: a calendar slot, or (M4c) the place of a world boss no slot starts (Skla'Risha's Trembling Valley).
    const WorldSlot* slot = nullptr;
    const WorldLocation* location = nullptr;
    if (!event->slots.empty()) {
        const int place = region_place ? region_place : options.place ? options.place : 1;
        if (place < 1 || place > static_cast<int>(event->slots.size()))
            return refuse(fmt::format("it has {} places; {} is not one", event->slots.size(), place));
        slot = catalog_->slot(event->slots[static_cast<size_t>(place - 1)]);
        if (!slot) return refuse("its slot is not in the catalog");
        location = catalog_->location(slot->location);
    } else if (event->place) {
        if (options.place > 1) return refuse(fmt::format("it has 1 place; {} is not one", options.place));
        location = catalog_->location(event->place);
        if (!location) return refuse("its place is not in the catalog");
    } else {
        // M4d: a GM-only event with no place (the two node-war events) says why it is GM only and why it has none.
        return refuse(event->gm_only.empty()
                          ? std::string("it has no calendar slot and no place to stand at")
                          : "it has no calendar slot and no place to stand at (GM only: " + event->gm_only + ")");
    }
    // D2 (event_runtime.h): one live run per place of the event; an event whose activation reads an area-map variable
    // (Lawless PvP) once per level zone (M4c, INFERRED: its rule reads Lawless_PvP_Zone_Active of the place's level
    // zone, which its Spinup sets); the Harbinger's Master once.
    const uint64_t zone = slot ? slot->area_level_zone : 0;
    const uint64_t place = place_of(*event, slot);
    if (const auto* running = live(*event, place)) {
        if (!place) return refuse(fmt::format("it is running as run {}", running->id));
        const auto* where = catalog_->location(place);
        const auto where_name = where ? (where->display.empty() ? where->name : where->display) : id_text(place);
        if (zoned(*event))
            return refuse(fmt::format("it is running as run {} in that level zone ({})", running->id, where_name));
        return refuse(fmt::format("it is running as run {} at that place ({}{})", running->id, where_name,
                                  running->slot && slot && running->slot != slot
                                      ? fmt::format("; its slot {} and this one {} stand at the same place: one run "
                                                    "there at a time, INFERRED",
                                                    running->slot_key, slot->key)
                                      : std::string()));
    }
    const auto* quest = catalog_->quest(event->quest);
    if (!quest) return refuse("its root quest is not in the catalog");
    if ((event->disabled || quest->disabled) && !options.force)
        return refuse("retail disables it (add force to start it anyway)");
    if (const auto types = catalog_->unsupported_types(*event); !types.empty()) {
        std::string list;
        for (const auto& t : types) list += (list.empty() ? "" : ", ") + t;
        return refuse(fmt::format("it needs {} objectives, which the runtime does not run yet", list));
    }
    // M4c review issue 2: a zoned event's cooldown a restart left holds back that level zone only.
    if (const auto nb = not_before_for(*event, place); nb && *nb > sink_.wall_seconds() && !options.force) {
        const auto* lz = zoned(*event) ? catalog_->location(zone) : nullptr;
        return refuse(fmt::format("it cools down for {:.0f} s more{} (add force to start it anyway)",
                                  *nb - sink_.wall_seconds(),
                                  zoned(*event) ? fmt::format(" in that level zone ({})", lz ? lz->name : id_text(zone))
                                                : std::string()));
    }
    // Harbinger H0 (the owner's Q4: keep retail's lockout): the Master's rule is HarbingerLockout == 0, one Harbinger a
    // realm day. harbinger_lockout false (config/world-events.json) does not check it.
    const bool lockout_off = master && !config_.harbinger_lockout;
    const auto holds = lockout_off ? std::optional<bool>(true) : activation_holds(*quest, zone);
    if ((!holds || !*holds) && !options.force) {
        if (master && holds)
            return refuse(fmt::format("its activation rule does not hold ({}): one Harbinger a realm day -- "
                                      "HarbingerLockout is {} until the lockout reset sets it to 0 at its next fire "
                                      "(!worldevent schedule GBL_EVT_HAR_LockoutReset); add force to start it anyway, "
                                      "or set harbinger_lockout false in config/world-events.json",
                                      quest->activation->description, world_variable("HarbingerLockout")));
        return refuse(fmt::format("its activation rule {} ({}; add force to start it anyway)",
                                  holds ? "does not hold" : "cannot be answered", quest->activation->description));
    }
    const bool hidden = event->hidden || quest->title.empty();
    std::optional<Vec3> centre;
    if (location) centre = location->map_location ? location->map_location : location->origin;
    if (!centre && !hidden) return refuse("its place has no point");
    const bool stands = catalog_->stands_creatures(*event);
    if (stands)
        if (const auto why = sink_.stand_refusal()) return refuse(*why);
    std::shared_ptr<const WorldEventSets> sets;
    if (stands) {
        std::string error;
        sets = sets_.get(event->name, &error);
        if (!sets) return refuse(error);
    }
    const auto undoable = sets ? cannot_be_done(*event, *sets) : std::nullopt;
    if (undoable && !options.force)
        return refuse("it can never be done here: " + *undoable + " (add force to start it anyway)");
    auto held = held_trackers(*event, sets.get());

    auto made = std::make_unique<EventRun>();
    auto& run = *made;
    run.id = next_run_++;
    run.event = event;
    run.quest = quest;
    run.slot = slot;
    run.slot_key = slot ? slot->key : std::string{};
    run.location = location;
    run.level_zone = zone;
    run.place = place;
    run.centre = centre.value_or(Vec3{});
    if (options.here && centre) run.shift = {options.here->x - centre->x, options.here->y - centre->y, options.here->z - centre->z};
    run.centre = {run.centre.x + run.shift.x, run.centre.y + run.shift.y, run.centre.z + run.shift.z};
    // A place with no slot: the default radius (INFERRED), and its own id on the wire, as a slot's place.
    run.radius_cm = slot && slot->marker_radius_cm > 0 ? slot->marker_radius_cm : 20000;
    run.wire_location = slot ? (slot->wire_location ? slot->wire_location : slot->location) : event->place;
    run.hidden = hidden;
    run.resumable = hidden && !stands;
    run.started_at = now();
    run.sets = sets;
    run.held = std::move(held);
    run.defend_checked_at = run.started_at;
    run.quest_run = std::make_unique<WorldQuestRun>(*catalog_, event->quest, context_for(run.id, event->name, zone));
    const auto id = run.id;
    runs_.emplace(id, std::move(made));
    // M4b: a hidden creature event at a point (Kingfish: its slot not player_visible, its root with no title) counts
    // the players in its place, as a titled one does, and gives its reward to them; only the hidden controllers count
    // everyone (2.3.8; INFERRED for Kingfish: retail's count of a hidden event is not captured).
    const bool everyone = hidden && !(stands && centre && event->kind == "dynamic_world_event");
    EventArea area = everyone ? EventArea::everyone() : EventArea::of(location, centre.value_or(Vec3{}), run.radius_cm);
    // A legacy EventTracker, where the event has one and it holds every creature the run stands (tracker_area).
    const auto tracked =
        everyone ? TrackerArea{} : tracker_area(*event, slot, sets.get(), centre.value_or(Vec3{}), area);
    if (tracked.area) area = *tracked.area;
    if (!everyone && location) {
        if (const auto z_bounds = sink_.cave_z_bounds(*location)) area = area.with_z(z_bounds->first, z_bounds->second);
    }
    if (!everyone) area = area.moved(run.shift.x, run.shift.y, run.shift.z);
    membership_.open(id, area);
    book_.open(id, sets);
    say(&run, fmt::format("starts at {} ({}){}{}{}{}",
                          location ? location->display.empty() ? location->name : location->display
                                   : id_text(slot ? slot->location : event->place),
                          slot ? slot->key : std::string("its place, no slot"),
                          region ? fmt::format(", region {} ({})", region->name, region->code) : std::string(),
                          options.here ? ", moved to the GM (a test aid, not retail)" : "",
                          options.force ? ", forced" : lockout_off ? ", the lockout off (harbinger_lockout false)" : "",
                          by_text(options.by)));
    if (undoable) say(&run, "can never be done here: " + *undoable);
    if (!tracked.line.empty()) say(&run, tracked.line);
    if (master) say(&run, harbinger_core_line(*quest));
    // DESIGN.md 2.3.9: a tracker with nothing to track is held, said once per run, and the GM is warned below. Harbinger
    // H0: so are the Master's three P3 lobby chests, optional Interact objectives no server path opens.
    std::string held_text, held_chests;
    for (const auto& [objective, why] : run.held) {
        const auto* o = catalog_->objective(objective);
        if (o && o->type == WorldObjectiveType::Interact) {
            say(&run, fmt::format("Approximation: Interact {} is held: {}; it never resolves by itself (a GM's skip "
                                  "succeeds it), its other actions still apply",
                                  o->name, why));
            held_chests += (held_chests.empty() ? "" : ", ") + o->name;
            continue;
        }
        say(&run, fmt::format("DefendNPC {} is held: {}; it never resolves by itself, its timer and other actions "
                              "still apply (rule 2.3.9)",
                              o ? o->name : id_text(objective), why));
        held_text += fmt::format("{}{} ({})", held_text.empty() ? "" : "; ", o ? o->name : id_text(objective), why);
    }
    // Harbinger H1: its region's Exterior stands with the run (or, all day, is counted).
    const auto exterior_text = master ? stand_exterior(run, "start") : std::string();
    WorldQuestEffects fx;
    run.quest_run->start(run.started_at, fx);
    sink_.run_opened(run);
    apply(id, fx);
    dirty_ = true;
    save_state();
    result.ok = true;
    result.run = id;
    const auto* still = this->run(id);
    result.message = fmt::format("{} \"{}\" started as run {} at {}.", event->name, quest->title, id,
                                 location ? (location->display.empty() ? location->name : location->display)
                                          : id_text(slot ? slot->location : event->place));
    if (still) result.message += fmt::format(" {} creatures to stand.", book_.pending(id));
    if (undoable) result.message += " It can never be done here: " + *undoable + ".";
    if (!held_text.empty())
        result.message += " Warning: DefendNPC tracker(s) held, never resolved by themselves (rule 2.3.9): " +
                          held_text + ".";
    if (master)
        result.message += fmt::format(" Region {}; only its core runs (the corruption spread is left out); {} ({}). "
                                      "HarbingerLockout = {} now{}.",
                                      region ? region->name : std::string_view("of its slot"), chests_line(),
                                      held_chests.empty() ? "none" : held_chests, world_variable("HarbingerLockout"),
                                      lockout_off ? " (not checked: harbinger_lockout false)"
                                                  : " (one Harbinger a realm day)");
    if (master) result.message += exterior_text;
    return result;
}

namespace {

/// What a DefendNPC objective's sets hold that this server can stand (rule 2.3.9): `stands` false when no member of
/// them has a Blueprint (a chest is no member); `sets` and `classes` name them for a GM.
struct DefendedSets {
    bool stands = false;
    std::string sets, classes;
};

DefendedSets defended_sets(const WorldObjective& o, const WorldEventSets* sets) {
    DefendedSets out;
    std::set<std::string> classes;
    for (const auto set_id : o.defend->sets) {
        const auto* set = sets ? sets->set(set_id) : nullptr;
        out.sets += (out.sets.empty() ? "" : ", ") + (set ? set->name : id_text(set_id));
        if (set)
            for (const auto& e : set->entries)
                for (const auto& c : e.classes) {
                    if (!e.object()) classes.insert(c.class_name);
                    out.stands = out.stands || (c.blueprint && !e.object());
                }
    }
    for (const auto& c : classes) out.classes += (out.classes.empty() ? "" : ", ") + c;
    return out;
}

}  // namespace

std::map<uint64_t, std::string> EventRuntime::held_trackers(const WorldEvent& event, const WorldEventSets* sets) const {
    std::map<uint64_t, std::string> out;
    const auto core = harbinger::core_quests(event);  // every quest of any other event
    for (const auto& node : event.tree) {
        const auto* quest = catalog_->quest(node.quest);
        if (!quest || !core.count(node.quest)) continue;
        for (const auto id : quest->objectives) {
            const auto* o = catalog_->objective(id);
            if (!o || out.count(id) || harbinger::left_out(event, node.quest, id)) continue;
            if (harbinger::held_interact(event, node.quest, *o)) {
                // Harbinger H8a: whether its chest stands is the operator's harbinger_chests (H8a review).
                out[id] = chest_mode() == harbinger::ChestMode::Off
                              ? "a chest no server path opens yet (an optional Interact objective; Harbinger H0: its "
                                "chest stands nothing, harbinger_chests off, and its 60 s channel is H8b's)"
                              : fmt::format("a chest no server path opens yet (an optional Interact objective; Harbinger "
                                            "H0: its chest stands at P3 since H8a, harbinger_chests {}, and its 60 s "
                                            "channel is H8b's)",
                                            harbinger::chest_mode_word(chest_mode()));
                continue;
            }
            if (o->type != WorldObjectiveType::DefendNPC) continue;
            if (!o->defend || o->defend->sets.empty()) {
                out[id] = "it names no set (PopulationSetsToDefend is empty)";
                continue;
            }
            if (const auto d = defended_sets(*o, sets); !d.stands) out[id] = "it defends a set that cannot stand: " + d.sets;
        }
    }
    return out;
}

WorldQuestRun::DefendCensusFn EventRuntime::defend_census(const EventRun& run) {
    return [this, &run](const QuestRun& quest, const ObjectiveRun&,
                        const WorldObjective& o) -> std::optional<DefendCensus> {
        if (!o.defend || run.held.count(o.id)) return std::nullopt;
        auto c = book_.census(run.id, o.defend->sets, o.defend->use_quest_context ? quest.quest : 0);
        // A set this run borrowed (#1071: its world spawn group stood for another run first) has its creatures in the
        // run that lent it, and they are what the tracker tracks: the group is one actor in retail's world. Angry
        // Harvest #2 (KaBloom, M1101) borrows the set Angry Harvest (M703) stands at Wildbloom Hill; its "Remaining"
        // tracker found nothing of it in its own book and never resolved (0 of 81 live runs won). The lender's slots
        // are counted as they are, deaths before the borrow included, and without the quest filter (a lender's quest
        // is its own).
        for (const auto set : o.defend->sets) {
            if (!run.borrowed_sets.count(set)) continue;
            for (const auto& [other_id, other] : runs_) {
                const bool lends = other_id != run.id &&
                                   std::any_of(other->groups_stood.begin(), other->groups_stood.end(),
                                               [set](const auto& stood) { return stood.second == set; });
                if (!lends) continue;
                const auto lent = book_.census(other_id, {set});
                c.stood += lent.stood;
                c.alive += lent.alive;
                c.waiting += lent.waiting;
                c.gone += lent.gone;
                c.actors.insert(c.actors.end(), lent.actors.begin(), lent.actors.end());
                break;
            }
        }
        // Nothing of its sets stood or waits to (not activated yet, or each stand refused): nothing to track now.
        if (!c.stood && !c.waiting) return std::nullopt;
        DefendCensus out;
        out.stood = c.stood;
        out.alive = c.alive;
        out.waiting = c.waiting;
        out.gone = c.gone;
        if (WorldQuestRun::health_tracker(o)) {
            // The mean of the tracked members' shares: a dead one 0, one not up yet full.
            double sum = static_cast<double>(c.waiting);
            for (const auto& actor : c.actors) sum += std::clamp(sink_.health_share(actor).value_or(1.0), 0.0, 1.0);
            const size_t n = c.alive + c.waiting + c.gone;
            out.health = n ? sum / static_cast<double>(n) : 1.0;
        }
        return out;
    };
}

void EventRuntime::check_defence(uint64_t id, double t) {
    const auto it = runs_.find(id);
    if (it == runs_.end()) return;
    auto& run = *it->second;
    run.defend_checked_at = t;
    WorldQuestEffects fx;
    run.quest_run->advance(t, fx);
    run.quest_run->defend(t, defend_census(run), fx);
    if (!fx_empty(fx)) apply(id, fx);
}

// A required Kill objective whose pool stands nothing (Arbor Overrun's egg clutches). M4a: also an optional one with a
// pool that stands nothing -- Unpleasant Hill's "Investigate Squirming Mounds", whose success alone leads on to its
// bosses (its timer leads to "Germination aborted") -- and an interactable with no Blueprint whose use is a
// GameEventTrigger response, which moves the event and is not built (Thrumchurn Wheel's gearbox: its Waiting stage
// counts "Gearbox Count" > 1, and only that response raises it past 1).
std::optional<std::string> EventRuntime::cannot_be_done(const WorldEvent& event, const WorldEventSets& sets) const {
    for (const auto& [set_id, set] : sets.sets())
        for (const auto& entry : set.entries) {
            bool trigger = false;
            for (const auto& i : entry.interact)
                for (const auto& r : i.responses) trigger = trigger || r.type == "GameEventTrigger";
            const bool stands = std::any_of(entry.classes.begin(), entry.classes.end(),
                                            [](const EventSetClass& c) { return c.blueprint; });
            if (trigger && !stands && !entry.classes.empty())
                return fmt::format("it waits on {} of set {}, an interactable whose use moves the event (a "
                                   "GameEventTrigger response), with no Blueprint this server can stand and no "
                                   "interaction built for it",
                                   entry.classes.front().class_name, set.name);
        }
    if (const auto why = variable_never_holds(event)) return why;
    // Harbinger H0: the Master's spread never runs here, so nothing of it holds the Master back.
    const auto core = harbinger::core_quests(event);
    for (const auto& node : event.tree) {
        const auto* quest = catalog_->quest(node.quest);
        if (!quest || !core.count(node.quest)) continue;
        for (const auto id : quest->objectives) {
            if (harbinger::left_out(event, node.quest, id)) continue;
            const auto* o = catalog_->objective(id);
            // M4b review issue 3 (the owner's decision on DESIGN.md Q10: the two missing-NPC events refuse to start
            // until their NPC exists): a DefendNPC objective whose sets name members, none with a Blueprint this server
            // can stand -- The Hills Have Knives' settlers and caravan, Aeterna's Climb's priestess. The NPC it defends
            // is not there, so its tracker is held (rule 2.3.9) and the run cannot go as its data says: Hills, with no
            // stage and no timer, stood for good and held its next slot. Forced, it runs held, as before. A tracker
            // that names no set (AmbushCaravanDown_SecureArea, which its kills succeed) is only held.
            if (o && o->type == WorldObjectiveType::DefendNPC && o->defend && !o->defend->sets.empty())
                if (const auto d = defended_sets(*o, &sets); !d.stands)
                    return fmt::format("its DefendNPC objective {} defends {} ({}), with no Blueprint this server can "
                                       "stand: the NPC it defends is not here, so its tracker is held (rule 2.3.9; "
                                       "refused until the NPC exists, DESIGN.md Q10)",
                                       o->name, d.sets, d.classes.empty() ? "no class" : d.classes);
            // M4b: a required objective that counts a turn-in, an ability or a dialogue -- no server path reports one
            // to the runtime yet (note_deed), so it stays at 0 (AmbushCaravanDown's 15 supplies, from crates with no
            // Blueprint besides).
            if (o && !o->optional && !o->succeed_on_timeout &&
                (o->type == WorldObjectiveType::TurnIn || o->type == WorldObjectiveType::UseAbility ||
                 o->type == WorldObjectiveType::Dialogue))
                return fmt::format("its objective {} \"{}\" ({} {}) counts what no server path reports to the runtime "
                                   "yet, so it stays at 0{}",
                                   o->name, o->text, o->type_name, o->count,
                                   o->timeout_s <= 0 ? std::string()
                                   : o->awake ? fmt::format(" and the run fails on its {:.0f} s timer", o->timeout_s)
                                              // M4b review issue 7: Caravan Down's starts once its SecureArea succeeds,
                                              // and the SecureArea's own 1800 s timer fails the run first.
                                              : fmt::format(" (it is not awake at the start; once started, its own "
                                                            "{:.0f} s timer fails it)",
                                                            o->timeout_s));
            // Raving Rabid (M707), the legacy copy of Grumpy Grem Outbreak: its boss objective counts Kill 100 with
            // display flavour 17 (Fraction | Decrement, client type layout;
            // design/world-events.json:49715-49717) against one boss, Thrasher; retail's maintained copy of the same
            // objective, GrumpyGremOutbreak_Kill_Boss, is Kill 1 (design/world-events.json:136924). One death never
            // reaches 100, so a played run stands at Thrasher for good. The legacy copy's count is taken as its error
            // (INFERRED); the only Kill 100 of flavour 17 in the data.
            if (o && o->type == WorldObjectiveType::Kill && o->count == 100 && o->display_flavor == 17)
                return fmt::format("its objective {} counts one boss to 100 (Kill 100, display flavour 17); retail's "
                                   "maintained copy of it, GrumpyGremOutbreak_Kill_Boss, is Kill 1, so this legacy "
                                   "copy's count is taken as its error (INFERRED) and a played run never finishes -- a "
                                   "forced run stands at the boss until a GM's skip or stop",
                                   o->name);
            if (!o || o->type != WorldObjectiveType::Kill || o->succeed_on_timeout || o->count == 0) continue;
            const auto* pool = sets.kills(id);
            if (o->optional && (!pool || pool->pool.empty())) continue;
            bool stands = false;
            std::set<std::string> classes;
            if (pool)
                for (const auto& [set_id, key] : pool->pool) {
                    const auto* set = sets.set(set_id);
                    const auto* entry = set ? set->entry(key) : nullptr;
                    if (!entry) continue;
                    for (const auto& c : entry->classes) {
                        classes.insert(c.class_name);
                        stands = stands || c.blueprint;
                    }
                }
            if (stands) continue;
            std::string names;
            for (const auto& c : classes) names += (names.empty() ? "" : ", ") + c;
            return fmt::format("its objective {} \"{}\" (Kill {}) counts only {}, with no Blueprint this server can "
                               "stand, so it stays at 0{}",
                               o->name, o->text, o->count, names.empty() ? "nothing" : names,
                               o->timeout_s > 0 ? fmt::format(" and the run fails on its {:.0f} s timer", o->timeout_s)
                                                : std::string());
        }
    }
    return std::nullopt;
}

// M4b: a Custom whose success leads on, with a rule on one of the event's own quest variables (a plain name, not a
// stage's NumObjectiveCompletions) that no action of the event raises and that no value the event sets, or starts it
// at, makes hold. Pilgrim's Piety's "Watching" stage waits for PilgrimRitual > 1; the event sets it to 0 and only the
// shrine's use raises it (AR_SA_0015_P1_Shrine_Inc, a GameEventTrigger response of a world prop, not built).
std::optional<std::string> EventRuntime::variable_never_holds(const WorldEvent& event) const {
    std::map<std::string, std::vector<int64_t>> values;  // a variable's set or initial values
    std::set<std::string> raised;
    std::vector<const WorldObjective*> rules;
    const auto read = [&](const WorldActionLists& lists) {
        for (const auto& list : lists.lists)
            for (const auto& a : list) {
                if (a.variable.empty()) continue;
                if (a.type_name == "SetQuestVariable") values[a.variable].push_back(a.value);
                else raised.insert(a.variable);
            }
    };
    const auto core = harbinger::core_quests(event);  // Harbinger H0: the Master's spread does not run
    for (const auto& node : event.tree) {
        const auto* quest = catalog_->quest(node.quest);
        if (!quest || !core.count(node.quest)) continue;
        read(quest->actions);
        for (const auto& v : quest->variables) values[v.name].push_back(v.value);
        for (const auto id : quest->objectives)
            if (const auto* o = harbinger::left_out(event, node.quest, id) ? nullptr : catalog_->objective(id)) {
                read(o->actions);
                if (o->type == WorldObjectiveType::Custom && o->criterion && o->criterion->kind == "LocalQuestVariable" &&
                    !o->criterion->variable.empty() && o->criterion->variable.find('.') == std::string::npos &&
                    !o->actions[Trigger::Success].empty() && o->timeout_s <= 0)
                    rules.push_back(o);
            }
    }
    for (const auto* o : rules) {
        const auto& c = *o->criterion;
        if (raised.count(c.variable)) continue;
        const auto holds = [&c](int64_t v) {
            if (c.op == "GreaterThan") return v > c.value;
            if (c.op == "GreaterThanOrEqual") return v >= c.value;
            if (c.op == "LessThan") return v < c.value;
            if (c.op == "LessThanOrEqual") return v <= c.value;
            if (c.op == "NotEqual") return v != c.value;
            return v == c.value;
        };
        const auto& vs = values[c.variable];
        if (std::any_of(vs.begin(), vs.end(), holds) || (vs.empty() && holds(0))) continue;
        std::string set;
        for (const auto v : vs) set += (set.empty() ? "" : ", ") + std::to_string(v);
        return fmt::format("its objective {} waits for {} {} {}, and nothing of the event raises {} (it sets it to {}): "
                           "what does is not built here",
                           o->name, c.variable, c.op, c.value, c.variable, set.empty() ? "nothing" : set);
    }
    return std::nullopt;
}

EventRuntime::Result EventRuntime::stop(std::string_view name, StopHow how, std::string_view by) {
    Result result;
    auto* run = named_run(name, result);
    if (!run) return result;
    const auto* event = run->event;
    const auto id = run->id;
    say(run, fmt::format("stop {}{}", how == StopHow::Expire ? "expire" : how == StopHow::Complete ? "complete" : "fail",
                         by_text(by)));
    WorldQuestEffects fx;
    const double t = now();
    if (how == StopHow::Expire) run->quest_run->expire(t, fx);
    else if (how == StopHow::Complete) run->quest_run->complete(t, fx);
    else run->quest_run->fail(t, fx);
    apply(id, fx);
    save_state();
    result.ok = true;
    result.run = id;
    result.message = fmt::format("{} run {} stopped ({}).", event->name, id,
                                 how == StopHow::Expire ? "expired" : how == StopHow::Complete ? "completed" : "failed");
    return result;
}

bool EventRuntime::is_world_boss_event(std::string_view event_name) {
    // design/world-events.json: retail's world-boss quests carry this word in their names.
    constexpr std::string_view kWord = "worldboss";
    const auto it = std::search(event_name.begin(), event_name.end(), kWord.begin(), kWord.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == b;
    });
    return it != event_name.end();
}

void EventRuntime::set_world_bosses(bool on, std::string_view by) {
    if (on == world_bosses_on_) return;
    world_bosses_on_ = on;
    say(nullptr, fmt::format("world bosses {}{}", on ? "on: their events may start again" : "off: their events do not start",
                             by_text(by)));
    if (on) return;
    std::vector<std::pair<uint64_t, std::string>> going;  // stop erases from runs_
    for (const auto& [id, run] : runs_)
        if (is_world_boss_event(run->event->name)) going.emplace_back(id, run->event->name);
    for (const auto& [id, name] : going) {
        say(nullptr, fmt::format("{} run {} is stopped: world bosses are off", name, id));
        stop(std::to_string(id), StopHow::Expire, by);
    }
}

EventRuntime::Result EventRuntime::skip(std::string_view name, std::string_view by) {
    Result result;
    auto* run = named_run(name, result);
    if (!run) return result;
    const auto* event = run->event;
    const auto id = run->id;
    WorldQuestEffects fx;
    const double t = now();
    run->quest_run->advance(t, fx);
    const auto skipped = run->quest_run->skip(0, t, fx);
    say(run, fmt::format("skip {}{}", skipped ? catalog_->objective(skipped)->name : "nothing", by_text(by)));
    // Explicit GM skips bypass contribution gating just like stage jumps so GMs can step into reward stages to test them.
    apply(id, fx, /*require_contribution=*/false);
    // Left with nothing counting and nothing due (a skip of nothing, or a data path the skip could not take on): it
    // would stand until a GM stops it, holding its later slots. It expires, as a stop does.
    bool ended_here = false;
    if (const auto found = runs_.find(id); found != runs_.end() && found->second->quest_run->stranded()) {
        auto* still = found->second.get();
        say(still, "nothing counts and nothing is due after the skip: the run expires");
        WorldQuestEffects end_fx;
        still->quest_run->expire(t, end_fx);
        apply(id, end_fx);
        ended_here = true;
    }
    save_state();
    result.ok = skipped != 0 || ended_here;
    result.run = id;
    if (skipped)
        result.message = fmt::format("{} run {}: {} succeeded{}.", event->name, id, catalog_->objective(skipped)->name,
                                     ended_here ? "; nothing counted after it, so the run expired" : "");
    else
        result.message = ended_here ? fmt::format("{} run {}: nothing to skip and nothing counting: expired.",
                                                  event->name, id)
                                    : fmt::format("{} run {}: no stage to skip.", event->name, id);
    return result;
}

EventRuntime::Result EventRuntime::stage(std::string_view name, std::string_view which, std::string_view by) {
    Result result;
    auto* run = named_run(name, result);
    if (!run) return result;
    const auto* event = run->event;
    const bool master = harbinger::is_master(*event);
    if (master && harbinger::phase_of_word(which)) return harbinger_phase(*run, which, by);
    const auto& objectives = run->quest->objectives;
    uint64_t target = 0;
    try {
        size_t used = 0;
        const auto n = std::stoul(std::string(which), &used);
        if (used == which.size() && n >= 1 && n <= objectives.size()) target = objectives[n - 1];
    } catch (const std::exception&) {
    }
    if (!target)
        for (const auto o : objectives)
            if (const auto* d = catalog_->objective(o); d && (same_name(d->name, which) || same_name(d->text, which)))
                target = o;
    if (!target) {
        // M4b review issue 7: the verb takes the command's last word as the stage, so a name with a space in it (Rosefall's
        // "Stage 3_...", Aeterna's "Stay Dead_...") is reached by its number; `info` lists the numbers.
        result.message = fmt::format("{} has no stage \"{}\" (1 to {}, or an objective's name with no space in it; "
                                     "!worldevent info lists the numbers).",
                                     event->name, which,
                                     objectives.size());
        return result;
    }
    // Harbinger H0: an objective of the spread never runs here.
    if (harbinger::left_out(*event, run->quest->id, target)) {
        result.run = run->id;
        result.message = fmt::format("{} run {}: {} is left out here (only the Harbinger's core runs: root objectives "
                                     "35, 36, 38 and 56-62); nothing changed. Its phases: !worldevent stage harbinger "
                                     "p0 | p1 | p2 | p3 | victory.",
                                     event->name, run->id, catalog_->objective(target)->name);
        return result;
    }
    const auto id = run->id;
    WorldQuestEffects fx;
    const double t = now();
    run->quest_run->advance(t, fx);
    const bool ok = run->quest_run->jump_to(target, t, fx);
    say(run, fmt::format("stage {} ({}){}", which, catalog_->objective(target)->name, by_text(by)));
    // Harbinger H3a: what the jump skips of the actors' functions, said once a run.
    if (master && ok) say_once(*run, std::string(harbinger::kActorsJumpNote));
    // Explicit GM stage jumps bypass contribution gating so GMs can jump straight to a reward stage to test it.
    apply(id, fx, /*require_contribution=*/false);
    save_state();
    result.ok = ok;
    result.run = id;
    result.message = fmt::format("{} run {}: {} {}.", event->name, id, catalog_->objective(target)->name,
                                 ok ? "is the stage now" : "could not be jumped to");
    // A raw jump stopped every other counting root objective without its actions: the Void Gate and the P0-P3 gate too.
    if (master && ok)
        result.message += " Warning: a raw stage jump stops every other counting root objective, the Void Gate (59) "
                          "and the P0-P3 gate (60) with them; the phase words (p0, p1, p2, p3, victory) keep them.";
    return result;
}

EventRuntime::Result EventRuntime::harbinger_phase(EventRun& named, std::string_view which, std::string_view by) {
    Result result;
    const auto id = named.id;
    const auto* event = named.event;
    const auto wanted = *harbinger::phase_of_word(which);
    result.run = id;
    const auto find = [this, id]() -> EventRun* {
        const auto it = runs_.find(id);
        return it == runs_.end() ? nullptr : it->second.get();
    };
    const double t = now();
    {
        WorldQuestEffects fx;
        named.quest_run->advance(t, fx);
        apply(id, fx);
    }
    std::string done;  // the phase objectives succeeded, in turn
    std::string stopped;
    for (size_t step = 0; step < 8; ++step) {
        auto* run = find();
        if (!run) break;
        const auto at = harbinger::phase_now(*run->quest_run);
        if (!at) {
            stopped = "it is in no phase";
            break;
        }
        if (*at >= wanted) {
            if (step == 0) {
                result.message = *at == wanted
                                     ? fmt::format("{} run {} is in {} already; nothing changed.", event->name, id,
                                                   harbinger::phase_word(*at))
                                     : fmt::format("{} run {} is in {}, past {}: a phase is never gone back to; "
                                                   "nothing changed (a raw !worldevent stage <event> <n> jumps "
                                                   "anywhere, and stops the Void Gate and the P0-P3 gate).",
                                                   event->name, id, harbinger::phase_word(*at),
                                                   harbinger::phase_word(wanted));
                return result;
            }
            break;
        }
        const auto objective = harbinger::phase_objective(*at);
        const auto* d = catalog_->objective(objective);
        const auto* s = run->quest_run->root().objective(objective);
        if (!d || !s || !s->counting()) {
            stopped = fmt::format("{} ({}) is not counting", d ? d->name : id_text(objective), harbinger::phase_word(*at));
            break;
        }
        WorldQuestEffects fx;
        const bool ok = run->quest_run->skip(objective, t, fx) != 0;
        say(run, fmt::format("stage {}: {} {} (phase {}){}", which, d->name, ok ? "succeeds" : "could not succeed",
                             harbinger::phase_word(*at), by_text(by)));
        // Harbinger H3a: what the jump skips of the actors' functions, said once a run.
        if (ok) say_once(*run, std::string(harbinger::kActorsJumpNote));
        apply(id, fx);
        if (!ok) {
            stopped = d->name + " could not succeed";
            break;
        }
        done += (done.empty() ? "" : ", ") + d->name;
    }
    save_state();
    const auto* run = find();
    const auto now_at = run ? harbinger::phase_now(*run->quest_run) : std::nullopt;
    result.ok = now_at == wanted;
    result.message = fmt::format("{} run {}: {} succeeded in turn; {}{}.", event->name, id,
                                 done.empty() ? std::string("nothing") : done,
                                 !run ? std::string("the run has ended")
                                      : fmt::format("it is in {} now", now_at ? harbinger::phase_word(*now_at) : "no phase"),
                                 stopped.empty() ? std::string() : " (stopped: " + stopped + ")");
    return result;
}

// ---- Harbinger H1: the Exterior --------------------------------------------------------------------------------------

harbinger::ExteriorMode EventRuntime::exterior_mode() const {
    // WorldEventConfig::from_json refuses any other word; a config made in code with one stands all.
    return harbinger::exterior_mode(config_.harbinger_exterior).value_or(harbinger::ExteriorMode::All);
}

// ---- Harbinger H8a: P3's Blood Hoard chests ----------------------------------------------------------------------------

harbinger::ChestMode EventRuntime::chest_mode() const {
    // WorldEventConfig::from_json refuses any other word; a config made in code with one stands none.
    return harbinger::chest_mode(config_.harbinger_chests).value_or(harbinger::ChestMode::Off);
}

bool EventRuntime::ready_blood_hoard(EventStand& stand) {
    const auto it = runs_.find(stand.run);
    EventRun* run = it != runs_.end() ? it->second.get() : nullptr;
    const auto mode = chest_mode();
    if (mode == harbinger::ChestMode::Off) {
        book_.stand_failed(stand.actor_id);
        if (run)
            say_once(*run, "P3's Blood Hoard chests stand nothing here: harbinger_chests off (config/world-events.json); "
                           "their slots are down for the run");
        return false;
    }
    stand.open_class_path = std::string(harbinger::chest_open_class(mode));
    if (run) {
        if (mode == harbinger::ChestMode::Own)
            say_once(*run, fmt::format("Approximation: {} -- {}", harbinger::kChestOwnApproximation,
                                       harbinger::kChestOwnNote));
        else
            say_once(*run, fmt::format("Approximation: {} -- {}", harbinger::kChestStandInApproximation,
                                       harbinger::kChestStandInNote));
        // The open sends no yaw (H8a review): said once a run, whichever class.
        say_once(*run, fmt::format("Approximation: {} -- {}", harbinger::kChestYawApproximation, harbinger::kChestYawNote));
    }
    return true;
}

bool EventRuntime::chest_markers(const EventRun& run, uint64_t objective) const {
    return config_.harbinger_chest_markers && chest_mode() != harbinger::ChestMode::Off &&
           harbinger::chest_letter(objective) && harbinger::is_master(*run.event);
}

std::string EventRuntime::chests_line() const {
    const auto mode = chest_mode();
    if (mode == harbinger::ChestMode::Off)
        return "the chests of P3 are held and stand nothing (harbinger_chests off), nothing here opens them";
    return fmt::format("the chests of P3 stand at P3 as {}{} but are held, nothing here opens them yet (H8b)",
                       mode == harbinger::ChestMode::Own ? "their own class EVT_GLB_0000_BloodHoard_Chest_C"
                                                         : "Event_RewardCache_KaelarRVR_C (harbinger_chests stand_in)",
                       config_.harbinger_chest_markers ? ", a circle on the map each" : "");
}

bool EventRuntime::all_day_wanted() const {
    return config_.exterior_always_on && exterior_mode() != harbinger::ExteriorMode::Off;
}

std::string EventRuntime::stand_exterior(EventRun& run, std::string_view when) {
    const auto mode = exterior_mode();
    const auto mode_word = harbinger::exterior_mode_word(mode);
    const auto* region = run.slot ? harbinger::region_of_location(run.slot->location) : nullptr;
    const auto* ext = region && run.sets ? run.sets->exterior(region->code) : nullptr;
    if (!ext) {
        say(&run, "no Exterior: world-event-sets.json holds none for its region");
        return " No Exterior: the sets file holds none for its region.";
    }
    const auto off_said = [&] {
        say_once(run, "Approximation: harbinger_exterior off (config/world-events.json) -- no Exterior stands, so P0's "
                      "bar cannot fill: go on with !worldevent stage harbinger p1 (Harbinger H1)");
    };
    const auto phase = harbinger::phase_now(*run.quest_run);
    const bool wanted = harbinger::exterior_wanted(mode, phase);
    // H1 review: the switch is read at start-up only, so a restart is how an operator changes it -- it holds for a run
    // the restart resumes too. Its book brought back what the mode no longer wants (off, or p0 past P0): it goes now.
    if (const auto owned = book_.owned(run.id, run.quest->id, ext->group); owned && !wanted && !all_day_wanted()) {
        const auto gone = book_.retire_owner(run.id, run.quest->id, ext->group);
        book_.owner_ended(run.id, run.quest->id, ext->group);
        for (const auto& a : gone) sink_.retire(a);
        run.exterior_group = ext->group;
        run.exterior_retired = true;
        if (mode == harbinger::ExteriorMode::Off) off_said();
        else exterior_mode_said(run);
        const auto why = mode == harbinger::ExteriorMode::Off
                             ? std::string("harbinger_exterior off")
                             : fmt::format("harbinger_exterior {} and the run is past P0 ({})", mode_word,
                                           phase ? harbinger::phase_word(*phase) : std::string_view("no phase"));
        say(&run, fmt::format("its Exterior {}: the {} brought back {} slot(s) of it, and {}: all retired, none stands "
                              "again (the switch holds for a resumed run)",
                              ext->group_name, when, owned, why));
        return fmt::format(" Its Exterior ({}) does not stand: {} retired the {} slot(s) the {} brought back{}.",
                           ext->group_name, why, owned, when,
                           mode == harbinger::ExteriorMode::Off
                               ? "; P0's bar cannot fill, go on with !worldevent stage harbinger p1"
                               : "");
    }
    if (mode == harbinger::ExteriorMode::Off) {
        off_said();
        return " No Exterior stands (harbinger_exterior off): P0's bar cannot fill; go on with !worldevent stage "
               "harbinger p1.";
    }
    const auto* bar = catalog_->objective(harbinger::kP0Bar);
    const auto* kill = catalog_->objective(harbinger::kP0Kill);
    const int64_t need = bar && bar->criterion ? bar->criterion->value : 100;
    const uint32_t each = kill ? kill->count : 5;
    const auto outside = run.location && run.location->extents ? harbinger::entries_outside(*ext, *run.location->extents) : 0;
    say_once(run, fmt::format("Approximation: P0's bar counts the deaths of the run's own creatures a participant killed "
                              "or hurt -- P0_Kill's query ALL(character), which every Ancient of its sets holds "
                              "(character.ancient); in P0 only the Exterior stands -- every {} deaths +1 assault, {} to "
                              "fill it ({} kills within {:.0f} s); retail's own area rule is UNKNOWN, and {} of the {} "
                              "Exterior's "
                              "{} placed entries stand outside the run's box, where a player is no participant "
                              "(Harbinger H1)",
                              each, need, need * each, bar ? bar->timeout_s : 18000.0, outside, region->code,
                              ext->entries()));
    const auto sets = harbinger::exterior_sets(*ext);
    if (all_day_wanted()) {
        // The group stands once in the world (#1071's rule): the all-day Exterior's creatures, counted here.
        for (const auto set : sets) run.borrowed_sets.insert(set);
        run.exterior_all_day = true;
        // A resume whose book held its own (saved with exterior_always_on false): it goes, the all-day one counts. Its
        // slots, not its live actors, are what is said (H1 finish): at a resume every restored slot waits to stand, so
        // none of them is a live actor yet.
        const size_t own = book_.owned(run.id, run.quest->id, ext->group);
        if (own) {
            const auto gone = book_.retire_owner(run.id, run.quest->id, ext->group);
            book_.owner_ended(run.id, run.quest->id, ext->group);
            for (const auto& a : gone) sink_.retire(a);
        }
        run.exterior_group = 0;
        say(&run, fmt::format("its Exterior {} stands all day (exterior_always_on{}): the deaths of its creatures "
                              "count here, and the run stands none of it{}",
                              ext->group_name, all_day_.empty() ? ", from the first tick the stand gate allows" : "",
                              own ? fmt::format(" ({} slot(s) of its own that the {} brought back retired)", own, when)
                                  : std::string()));
        return fmt::format(" Its Exterior ({}) stands all day (exterior_always_on): its kills count here.",
                           ext->group_name);
    }
    exterior_mode_said(run);
    if (const auto owned = book_.owned(run.id, run.quest->id, ext->group)) {
        // A resume: its book brought its Exterior back with the rest. The mode holds for it (H1 review): the placements
        // it no longer wants go (half after all: every second one), and those it wants that the book does not hold
        // stand (all, or p0 in P0, after half). One set a placement, none shared (test_harbinger_rules exterior_data),
        // so a placement is its set.
        run.exterior_group = ext->group;
        const auto placements = harbinger::exterior_placements(*ext, *run.sets, mode, run.slot->location);
        std::set<uint64_t> keep;
        for (const auto& p : placements) keep.insert(p.set);
        const auto held = book_.owned_sets(run.id, run.quest->id, ext->group);
        std::set<uint64_t> drop;
        for (const auto s : held)
            if (!keep.count(s)) drop.insert(s);
        size_t dropped = 0, added = 0, added_placements = 0;
        if (!drop.empty()) {
            for (const auto& a : book_.retire_owner_sets(run.id, run.quest->id, ext->group, drop)) sink_.retire(a);
            dropped = owned - book_.owned(run.id, run.quest->id, ext->group);
        }
        const double t = now();
        for (const auto& p : placements)
            if (!held.count(p.set))
                if (const auto n = book_.activate(run.id, p, run.quest->id, ext->group, t, run.shift)) {
                    added += n;
                    ++added_placements;
                }
        const auto changed =
            drop.empty() && !added
                ? std::string()
                : fmt::format("; the switch holds for a resumed run: {} slot(s) of {} placement(s) retired and {} of {} "
                              "placement(s) added to stand -- {} slot(s) of {} placement(s) now",
                              dropped, drop.size(), added, added_placements,
                              book_.owned(run.id, run.quest->id, ext->group), placements.size());
        say(&run, fmt::format("its Exterior {}: {} slot(s) in the book the {} brought back (harbinger_exterior {}){}",
                              ext->group_name, owned, when, mode_word, changed));
        if (changed.empty()) return fmt::format(" Its Exterior ({}): {} slot(s), as saved.", ext->group_name, owned);
        return fmt::format(" Its Exterior ({}): {} slot(s) as saved, now {} (harbinger_exterior {}).", ext->group_name,
                           owned, book_.owned(run.id, run.quest->id, ext->group), mode_word);
    }
    if (!wanted) {
        run.exterior_retired = true;
        say(&run, fmt::format("its Exterior {} does not stand: harbinger_exterior {} and the run is past P0", ext->group_name,
                              mode_word));
        return fmt::format(" Its Exterior does not stand (harbinger_exterior {}, past P0).", mode_word);
    }
    std::vector<std::string> skipped;
    const auto placements = harbinger::exterior_placements(*ext, *run.sets, mode, run.slot->location, &skipped);
    const double t = now();
    size_t n = 0;
    for (const auto& p : placements) n += book_.activate(run.id, p, run.quest->id, ext->group, t, run.shift);
    run.exterior_group = ext->group;
    say(&run, fmt::format("Exterior {} (t361 {}, harbinger_exterior {}): {} to stand from {} of its {} placements, owned "
                          "by the run to its end",
                          ext->group_name, id_text(ext->group), mode_word, n, placements.size(), ext->placements.size()));
    if (!skipped.empty()) {
        std::sort(skipped.begin(), skipped.end());
        skipped.erase(std::unique(skipped.begin(), skipped.end()), skipped.end());
        std::string names;
        for (const auto& s : skipped) names += (names.empty() ? "" : ", ") + s;
        say_once(run, fmt::format("Approximation: the Exterior's {} is skipped: no Blueprint this server can stand (a "
                                  "prop, L1; Harbinger H1)",
                                  names));
    }
    return fmt::format(" Its Exterior ({}): {} creatures to stand (harbinger_exterior {}).", ext->group_name, n, mode_word);
}

void EventRuntime::settle_exterior(EventRun& run) {
    if (!run.exterior_group || run.exterior_retired) return;
    const auto mode = exterior_mode();
    const auto phase = harbinger::phase_now(*run.quest_run);
    if (harbinger::exterior_wanted(mode, phase)) return;
    const auto gone = book_.retire_owner(run.id, run.quest->id, run.exterior_group);
    book_.owner_ended(run.id, run.quest->id, run.exterior_group);
    for (const auto& a : gone) sink_.retire(a);
    run.exterior_retired = true;
    exterior_mode_said(run);
    say(&run, fmt::format("Exterior retired: {} creatures go and none stands again (harbinger_exterior {}; the run is "
                          "in {})",
                          gone.size(), harbinger::exterior_mode_word(mode),
                          phase ? harbinger::phase_word(*phase) : std::string_view("no phase")));
}

void EventRuntime::exterior_mode_said(EventRun& run) {
    const auto mode = exterior_mode();
    if (mode == harbinger::ExteriorMode::Half)
        say_once(run, "Approximation: harbinger_exterior half (config/world-events.json, a load fallback) -- only every "
                      "second placement of the run's Exterior stands, not every one the data places (Harbinger H1)");
    else if (mode == harbinger::ExteriorMode::P0)
        say_once(run, "Approximation: harbinger_exterior p0 (config/world-events.json, a load fallback) -- the run's "
                      "Exterior is retired once the run is past P0, not kept to its end (Harbinger H1)");
}

std::string EventRuntime::exterior_spent(const EventRun& run) const {
    if (!harbinger::is_master(*run.event) || run.exterior_all_day || run.exterior_retired || !run.exterior_group)
        return {};
    const auto phase = harbinger::phase_now(*run.quest_run);
    if (phase && *phase != harbinger::Phase::Warning && *phase != harbinger::Phase::P0) return {};
    const auto* region = run.slot ? harbinger::region_of_location(run.slot->location) : nullptr;
    const auto* ext = region && run.sets ? run.sets->exterior(region->code) : nullptr;
    if (!ext) return {};
    const auto sets = harbinger::exterior_sets(*ext);
    const auto c = book_.census(run.id, std::vector<uint64_t>(sets.begin(), sets.end()));
    if (c.alive || c.waiting || c.again) return {};
    return "P0's bar cannot fill: none of its Exterior is up, still to stand or waiting to stand again; go on with "
           "!worldevent stage harbinger p1";
}

std::string EventRuntime::commander_spent(const EventRun& run) const {
    if (!harbinger::is_master(*run.event) || !run.quest_run) return {};
    for (const auto& q : run.quest_run->quests()) {
        if (q.quest != harbinger::kP2Quest || !q.active()) continue;
        const auto* slay = q.objective(harbinger::kP2Slay);
        if (!slay || !slay->counting()) continue;
        const auto c = book_.census(run.id, {harbinger::kCommanderSet});
        if (c.alive || c.waiting || c.again) return {};
        const auto* region = run.slot ? harbinger::region_of_location(run.slot->location) : nullptr;
        const auto* commander = region ? harbinger::commander_of(region->code) : nullptr;
        const auto ends = run.quest_run->ends_at(*slay);
        return fmt::format("P2's commander {} is down for good ({}): NoRespawn, nothing stands it again, so P2_Slay fails "
                           "in {:.0f} s and Victory follows; go on with !worldevent stage harbinger p3",
                           commander ? commander->name : std::string_view("of this place"),
                           !c.stood     ? "it could not stand here"
                           : c.refused  ? "the server refused to stand it again"
                           : c.removed  ? "despawned"
                                        : "its death did not count: no participant killed or hurt it",
                           ends ? std::max(0.0, *ends - now()) : harbinger::kP2SlayS);
    }
    return {};
}

void EventRuntime::stand_exterior_all_day() {
    if (const auto why = sink_.stand_refusal()) {
        if (!all_day_said_) say(nullptr, "the all-day Harbinger Exterior (exterior_always_on) waits: " + *why);
        all_day_said_ = true;
        return;
    }
    const auto give_up = [this](const std::string& why) {
        all_day_given_up_ = true;
        say(nullptr, "the all-day Harbinger Exterior (exterior_always_on) does not stand: " + why);
    };
    const auto* master = catalog_->event(harbinger::kMaster);
    if (!master) return give_up("the catalog holds no Harbinger Master");
    std::string error;
    const auto sets = sets_.get(master->name, &error);
    if (!sets) return give_up(error);
    if (sets->exteriors().empty()) return give_up("world-event-sets.json holds no Exterior");
    book_.open(kAllDayExteriorRun, sets);
    const auto mode = exterior_mode();
    const double t = now();
    std::vector<std::string> skipped;
    std::string counts;
    for (const auto& region : harbinger::regions()) {
        const auto* ext = sets->exterior(region.code);
        size_t n = 0;
        if (ext)
            for (const auto& p : harbinger::exterior_placements(*ext, *sets, mode, 0, &skipped))
                n += book_.activate(kAllDayExteriorRun, p, sets->quest(), ext->group, t);
        all_day_[std::string(region.code)] = n;
        counts += fmt::format("{}{} {}", counts.empty() ? "" : ", ", region.code, n);
    }
    say(nullptr, fmt::format("the all-day Harbinger Exterior (exterior_always_on, harbinger_exterior {}): {} to stand, "
                             "until the server stops; a live Harbinger counts its region's kills (Harbinger H1){}",
                             harbinger::exterior_mode_word(mode), counts,
                             skipped.empty() ? "" : "; skipped, no Blueprint: " + skipped.front()));
    if (mode == harbinger::ExteriorMode::Half)  // once: the all-day Exterior stands once (H1 finish)
        say(nullptr, "Approximation: harbinger_exterior half (config/world-events.json, a load fallback) -- only every "
                     "second placement of the all-day Exterior stands, not every one the data places (Harbinger H1)");
    // A Harbinger live already (resumed before the first tick, or started while the gate refused) counts it now.
    std::vector<uint64_t> live;
    for (const auto& [id, r] : runs_)
        if (harbinger::is_master(*r->event) && !r->exterior_all_day) live.push_back(id);
    for (const auto id : live)
        if (const auto it = runs_.find(id); it != runs_.end()) stand_exterior(*it->second, "all-day Exterior");
}

std::string EventRuntime::harbinger_status(const EventRun& run) const {
    const auto* region = run.slot ? harbinger::region_of_location(run.slot->location) : nullptr;
    const auto phase = harbinger::phase_now(*run.quest_run);
    std::string assault = "P0 not started";
    for (const auto& q : run.quest_run->quests())
        if (q.quest == harbinger::kP0Quest) {
            const auto* bar = catalog_->objective(harbinger::kP0Bar);
            const auto it = q.locals.find(std::string(harbinger::kAssault));
            assault = fmt::format("P0's assault {}/{}", it == q.locals.end() ? 0 : it->second,
                                  bar && bar->criterion ? bar->criterion->value : 100);
        }
    std::string exterior = "no Exterior";
    const auto* ext = region && run.sets ? run.sets->exterior(region->code) : nullptr;
    if (ext) {
        const auto sets = harbinger::exterior_sets(*ext);
        const std::vector<uint64_t> list(sets.begin(), sets.end());
        // H1 finish: a slot a GM despawned never stands again, so it is not among the dead or waiting to stand again.
        const auto counts = [](std::string_view what, const EventSpawnBook::Census& c) {
            return fmt::format("{} {} up, {} still to stand, {} dead or waiting to stand again{}", what, c.alive, c.waiting,
                               c.gone - c.removed,
                               c.removed ? fmt::format(", {} despawned (never to stand again)", c.removed) : std::string());
        };
        // H1 review: the book's own count whenever it holds the run's Exterior, whatever the switch says -- of the sets
        // it still holds, so a placement the switch retired is not counted as waiting to stand again.
        const auto held = book_.owned_sets(run.id, run.quest->id, ext->group);
        if (run.exterior_all_day) {
            exterior = counts("the all-day Exterior", book_.census(kAllDayExteriorRun, list));
        } else if (!held.empty()) {
            exterior = counts("Exterior", book_.census(run.id, std::vector<uint64_t>(held.begin(), held.end())));
        } else if (run.exterior_retired) {
            exterior = fmt::format("Exterior retired (harbinger_exterior {})", harbinger::exterior_mode_word(exterior_mode()));
        } else if (run.exterior_group) {
            exterior = counts("Exterior", book_.census(run.id, list));
        } else if (exterior_mode() == harbinger::ExteriorMode::Off) {
            exterior = "no Exterior (harbinger_exterior off)";
        }
        if (const auto spent = exterior_spent(run); !spent.empty()) exterior += " -- " + spent;
    }
    // Harbinger H4: P1's step -- a countdown and its time left, or a wave's count and what of its set is up.
    std::string p1;
    for (const auto& q : run.quest_run->quests()) {
        if (q.quest != harbinger::kP1Quest || !q.active()) continue;
        for (const auto& w : harbinger::waves()) {
            if (const auto* s = q.objective(w.timer); s && s->counting()) {
                const auto ends = run.quest_run->ends_at(*s);
                p1 = fmt::format("; P1 counting down to {} ({:.0f} s left)", w.name,
                                 ends ? std::max(0.0, *ends - now()) : w.timer_s);
            }
            if (const auto* s = q.objective(w.wave); s && s->counting()) {
                const auto c = book_.census(run.id, {w.set});
                p1 = fmt::format("; P1 {} {}/{}, {} of its {} up, {} waiting to stand again", w.name, s->count, w.kills,
                                 c.alive, w.entries, c.again);
            }
        }
    }
    // Harbinger H5a: P2's step -- its countdown and its time left, or its commander (up, still to stand, or down for good)
    // and the Slay's time left.
    std::string p2;
    for (const auto& q : run.quest_run->quests()) {
        if (q.quest != harbinger::kP2Quest || !q.active()) continue;
        const auto* commander = region ? harbinger::commander_of(region->code) : nullptr;
        const auto who = commander ? fmt::format("{} ({})", commander->name, commander->class_name)
                                   : std::string("its commander");
        if (const auto* s = q.objective(harbinger::kP2Timer); s && s->counting()) {
            const auto ends = run.quest_run->ends_at(*s);
            p2 = fmt::format("; P2 counting down to the commander {} ({:.0f} s left)",
                             commander ? commander->name : std::string_view("of this place"),
                             ends ? std::max(0.0, *ends - now()) : harbinger::kP2TimerS);
        }
        if (const auto* s = q.objective(harbinger::kP2Slay); s && s->counting()) {
            const auto ends = run.quest_run->ends_at(*s);
            const double left = ends ? std::max(0.0, *ends - now()) : harbinger::kP2SlayS;
            const auto c = book_.census(run.id, {harbinger::kCommanderSet});
            if (const auto spent = commander_spent(run); !spent.empty()) p2 = "; " + spent;
            else if (c.alive) p2 = fmt::format("; P2 slay {}: up, {:.0f} s left", who, left);
            else p2 = fmt::format("; P2 slay {}: still to stand, {:.0f} s left", who, left);
        }
    }
    // Harbinger H7a: P3's step -- the loot or evacuation time left, each lobby's count (of what its region's filter
    // admits) and the named rares up.
    std::string p3;
    for (const auto& q : run.quest_run->quests()) {
        if (q.quest != harbinger::kP3Quest || !q.active()) continue;
        const auto left = [&](const ObjectiveRun& s, double whole) {
            const auto ends = run.quest_run->ends_at(s);
            return ends ? std::max(0.0, *ends - now()) : whole;
        };
        if (const auto* s = q.objective(harbinger::kP3LootTimer); s && s->counting())
            p3 = fmt::format("; P3 loot {:.0f} s left", left(*s, harbinger::kP3LootS));
        else if (const auto* e = q.objective(harbinger::kP3Evacuate); e && e->counting())
            p3 = fmt::format("; P3 evacuate {:.0f} s left", left(*e, harbinger::kP3EvacuateS));
        else
            p3 = "; P3";
        if (!run.sets) continue;
        std::string lobbies, rares;
        for (const char letter : {'A', 'B', 'C'}) {
            const auto c = book_.census(run.id, harbinger::lobby_sets(*run.sets, run.slot_key, letter), harbinger::kP3Quest);
            // A slot whose first stand the server refused (the Hoarder's chest prop) is in no count but `slots`.
            const size_t never = c.slots - c.alive - c.waiting - c.gone;
            std::string more;
            const auto add = [&](size_t n, std::string_view what) {
                if (n) more += fmt::format("{}{} {}", more.empty() ? "" : ", ", n, what);
            };
            add(c.waiting, "still to stand");
            add(c.again, "waiting to stand again");
            add(never, "could not stand");
            add(c.removed, "down for good");
            lobbies += fmt::format("{}{} {}/{} up{}", lobbies.empty() ? "" : ", ", letter, c.alive, c.slots,
                                   more.empty() ? std::string() : " (" + more + ")");
            for (const auto& name : c.rares) rares += fmt::format("{}\"{}\" ({})", rares.empty() ? "" : ", ", name, letter);
        }
        p3 += fmt::format(", lobbies {}; {}", lobbies, rares.empty() ? "no named rare up" : "rares up: " + rares);
        // Harbinger H8a: the Blood Hoard chests, as harbinger_chests stands them.
        const auto mode = chest_mode();
        if (mode == harbinger::ChestMode::Off) {
            p3 += "; Blood Hoard chests none (harbinger_chests off)";
        } else {
            const auto c = book_.census(
                run.id, std::vector<uint64_t>(harbinger::kChestSets.begin(), harbinger::kChestSets.end()),
                harbinger::kP3Quest);
            p3 += fmt::format("; Blood Hoard chests {}/{} up ({}, nothing opens them until H8b)", c.alive,
                              harbinger::kChestSets.size(), harbinger::chest_mode_word(mode));
        }
    }
    // Harbinger H3a: what its Blueprint functions set, state only, as a sentence of its own.
    return fmt::format(" Harbinger: region {}, phase {}, {}{}{}{}; {}. Actors (state only, nothing sent): {}.",
                       region ? region->code : std::string_view("?"),
                       phase ? harbinger::phase_word(*phase) : std::string_view("none"), assault, p1, p2, p3, exterior,
                       harbinger::describe(run.actors, now()));
}

EventRuntime::Result EventRuntime::fast_forward(std::string_view name, double seconds, std::string_view by) {
    Result result;
    auto* run = named_run(name, result);
    if (!run) return result;
    const auto* event = run->event;
    if (!(seconds > 0) || !std::isfinite(seconds)) {
        result.message = "Fast-forward takes a number of seconds above 0.";
        return result;
    }
    const auto id = run->id;
    say(run, fmt::format("fast-forward {} s{}", seconds, by_text(by)));
    book_.fast_forward(id, seconds);
    run->quest_run->fast_forward(seconds);
    harbinger::fast_forward(run->actors, seconds);  // H3a: the build-up's write comes sooner with the run's times
    WorldQuestEffects fx;
    run->quest_run->advance(now(), fx);
    // Every start moved: the members' trackers go again even when no stage changed, or their timers would count from
    // the old start while field 32 holds the new one (wire review F4).
    if (!run->quest_run->ended()) fx.changed.insert(run->quest_run->root_quest());
    apply(id, fx);
    save_state();
    result.ok = true;
    result.run = id;
    const auto* still = this->run(id);
    result.message = still ? fmt::format("{} run {} moved {} s on: {}.", event->name, id, seconds, stage_text(*still))
                           : fmt::format("{} run {} moved {} s on and ended.", event->name, id, seconds);
    return result;
}

EventRuntime::Result EventRuntime::despawn(std::string actor_id, std::string_view by) {
    Result result;
    if (!is_event_actor(actor_id)) {
        result.message = "That one is not a world-event creature.";
        return result;
    }
    const auto actor = book_.actor(actor_id);
    auto* owner = actor ? run(actor->run) : nullptr;
    // H5a review: the commander's line goes with the despawn that spends it, not with every later one of the run.
    const bool boss_was_spent = owner && !commander_spent(*owner).empty();
    if (!actor || !book_.retire_one(actor_id)) {
        result.message = actor_id + " is not a live world-event creature.";
        return result;
    }
    sink_.retire(actor_id);
    // Harbinger H5b2: a despawned commander's Void Wardens go with it.
    retire_summoned(actor_id, "their summoner was despawned");
    // H5a review: the slot is down for good; the next tick writes the state file, so a crash does not stand it again.
    dirty_ = true;
    // Harbinger H1 finish: the last of a run's Exterior gone in the warning or P0 leaves P0's bar nothing to count; H5a:
    // P2's commander despawned leaves P2_Slay nothing to kill.
    auto spent = owner ? exterior_spent(*owner) : std::string();
    if (const auto boss = owner && !boss_was_spent ? commander_spent(*owner) : std::string(); !boss.empty())
        spent += (spent.empty() ? "" : "; ") + boss;
    say(owner, fmt::format("despawn {} (slot {} does not stand again){}{}", actor_id, actor->slot, by_text(by),
                           spent.empty() ? "" : "; " + spent));
    result.ok = true;
    result.run = actor->run;
    result.message = actor_id + " is gone; its slot does not stand again." + (spent.empty() ? "" : " " + spent + ".");
    return result;
}

EventRuntime::Result EventRuntime::despawn_all(std::string_view name, std::string_view by) {
    Result result;
    auto* run = named_run(name, result);
    if (!run) return result;
    const auto* event = run->event;
    const bool boss_was_spent = !commander_spent(*run).empty();  // H5a review: said by the despawn that spends it
    const auto gone = book_.retire_all(run->id);
    for (const auto& a : gone) sink_.retire(a);
    if (!gone.empty()) dirty_ = true;  // H5a review: their slots are down for good, over a crash too
    // Harbinger H1 finish: in the warning or P0, a despawn of all that leaves none of the Exterior to come back; H5a: in
    // P2_Slay, its commander gone with them.
    auto spent = exterior_spent(*run);
    if (const auto boss = boss_was_spent ? std::string() : commander_spent(*run); !boss.empty())
        spent += (spent.empty() ? "" : "; ") + boss;
    say(run, fmt::format("despawn all: {} creatures{}{}", gone.size(), by_text(by), spent.empty() ? "" : "; " + spent));
    result.ok = true;
    result.run = run->id;
    result.message = fmt::format("{} run {}: {} creatures gone; the run goes on.{}", event->name, run->id, gone.size(),
                                 spent.empty() ? "" : " " + spent + ".");
    return result;
}

// ---- effects -----------------------------------------------------------------------------------------------------------

void EventRuntime::apply(uint64_t id, WorldQuestEffects& fx, bool require_contribution) {
    const auto it = runs_.find(id);
    if (it == runs_.end()) return;
    auto& run = *it->second;
    if (!fx_empty(fx)) dirty_ = true;
    const double t = now();
    for (const auto& line : fx.said) say(&run, line);
    // Harbinger H3a: the Master's Blueprint functions, kept as its actor state in the order its lists ran them. Any other
    // event's are not built (none in the data: all 40 are in the Master's tree).
    for (const auto& op : fx.npc_functions) {
        if (!harbinger::is_master(*run.event)) {
            say_once(run, fmt::format("ExecuteNPCBlueprintFunction is not built; skipped (first in {})", op.where));
            continue;
        }
        using Kind = harbinger::Dispatched::Kind;
        const auto done = harbinger::dispatch(run.actors, op.command, op.pop_filter, op.at);
        const bool kept = done.kind == Kind::Set || done.kind == Kind::Same || done.kind == Kind::NoArgument;
        if (kept) say_once(run, std::string(harbinger::kActorsNote));
        say(&run, fmt::format("{} ExecuteNPCBlueprintFunction {}{}", op.where, done.line,
                              kept ? " (state only, nothing sent)" : ""));
    }
    // M3: each new quest instance's roll, then the reward stages -- the 240 before the chest stands (need pkt320, then
    // pkt345).
    for (const auto index : fx.started_runs) roll_reward(run, index);
    for (const auto& [index, objective] : fx.reward_stages)
        reward_stage(run, index, objective, require_contribution);
    std::map<std::string, size_t> filtered_sets;  // Harbinger H0b: the sets a filter left out whole, by filter
    for (const auto& op : fx.spawns) {
        switch (op.kind) {
        case SpawnOp::Kind::Activate: {
            const auto* placement =
                run.sets ? run.sets->placement(op.quest, op.objective, op.list, op.action, op.spawn, run.slot_key) : nullptr;
            if (!placement) {
                say(&run, fmt::format("no placement of set {} ({} {} action {} entry {}) for slot {}", id_text(op.set),
                                      id_text(op.objective ? op.objective : op.quest), op.list, op.action, op.spawn,
                                      run.slot_key));
                break;
            }
            // #1071: retail's data has two events stand one world spawn group at one place (Angry Harvest's M703 and
            // M1101 both stand RVR_AelaWalls_T1Harvest_Event_M702_AngryHarvest at Wildbloom Hill, each from a slot every
            // 10 minutes); standing it for each doubled every creature. The group is one actor in retail's world, so a
            // second activation stands nothing more (INFERRED) and its kills count for both runs.
            if (const auto group = placement->anchor_group) {
                const EventRun* holder = nullptr;
                for (const auto& [other_id, other] : runs_)
                    if (other_id != id && other->groups_stood.count(group)) holder = other.get();
                if (holder) {
                    run.borrowed_sets.insert(op.set);
                    say(&run, fmt::format("set {}: its world spawn group {} stands for {} run {}; its kills count here too",
                                          id_text(op.set), id_text(group), holder->event->name, holder->id));
                    break;
                }
            }
            // Harbinger H4: an anchor the generator chose where the data finds none (Jundark's P1 waves at its
            // mis-tagged Pop socket, the plan's D13), said once a run with the generator's note.
            if (!placement->approximation.empty())
                say_once(run, fmt::format("Approximation: {} -- {}", placement->approximation, placement->note));
            std::string why;
            size_t filtered = 0;
            const auto* place_loc = catalog_->location(placement->location);
            const std::optional<Vec3> place_origin = place_loc ? place_loc->origin : std::nullopt;
            const auto n = book_.activate(id, *placement, op.quest, op.objective, t, run.shift, &why, &filtered,
                                          place_origin);
            if (n && placement->anchor_group) run.groups_stood[placement->anchor_group] = op.set;
            const auto* set = run.sets->set(op.set);
            // Harbinger H7a: an entry the generator placed where the data's own point would not do (TUR Lobby B's entry
            // 5 at its offset read as a world position, the plan's D14), said once a run as it is queued.
            if (n && set && run.sets->admits(set->filter, placement->location))
                for (const auto& e : placement->entries) {
                    const auto* entry = set->entry(e.key);
                    if (e.approximation.empty() || !entry || !run.sets->admits(entry->filter, placement->location))
                        continue;
                    say_once(run, fmt::format("Approximation: {} -- {}", e.approximation, e.note));
                }
            // Harbinger H0b: the region filter, said once a run; a set it leaves out whole is counted for one line.
            if (filtered) say_once(run, filter_line());
            if (!n && filtered && filtered == placement->entries.size() && set && set->filter) {
                const auto* f = run.sets->filter(set->filter);
                ++filtered_sets[f ? f->name : id_text(set->filter)];
                break;
            }
            if (n) say(&run, fmt::format("set {} {}: {} to stand{}{}{}", id_text(op.set), set ? set->name : "", n,
                                         why.empty() ? "" : " (", why, why.empty() ? "" : ")"));
            else say(&run, fmt::format("set {}: nothing to stand ({})", id_text(op.set), why.empty() ? "already standing" : why));
            break;
        }
        case SpawnOp::Kind::Deactivate: {
            const auto gone = book_.deactivate(id, op.set);
            for (const auto& a : gone) sink_.retire(a);
            std::erase_if(run.groups_stood, [&](const auto& stood) { return stood.second == op.set; });
            run.borrowed_sets.erase(op.set);
            say(&run, fmt::format("set {} deactivated: {} retired", id_text(op.set), gone.size()));
            break;
        }
        case SpawnOp::Kind::OwnerEnded: {
            book_.owner_ended(id, op.quest, op.objective);
            // Harbinger H4: a core objective whose spawns' DespawningStrategy is Immediate and which cleans up its
            // actions takes what it stood with it as it ends -- a P1 wave's leftovers and their waiting refills go
            // before the next countdown (INFERRED; harbinger::leftover_sets). Every other event keeps its creatures up
            // until its stage exits, as before. The rule is said once a run (`Approximation:`) as it first takes any.
            const auto sets = harbinger::leftover_sets(*catalog_, *run.event, op.quest, op.objective);
            if (sets.empty()) break;
            const auto gone = book_.retire_owner_sets(id, op.quest, op.objective, sets);
            for (const auto& a : gone) sink_.retire(a);
            if (!gone.empty()) {
                say_once(run, fmt::format("Approximation: {} -- {}", harbinger::kLeftoversApproximation,
                                          harbinger::kLeftoversNote));
                const auto* o = catalog_->objective(op.objective);
                say(&run, fmt::format("{} ended: {} of what it stood go with it (despawn Immediate, "
                                      "bCleanupActionsOnComplete)",
                                      o ? o->name : id_text(op.objective), gone.size()));
            }
            break;
        }
        case SpawnOp::Kind::RetireOwner: {
            const auto gone = book_.retire_owner(id, op.quest, op.objective);
            for (const auto& a : gone) sink_.retire(a);
            if (!gone.empty()) say(&run, fmt::format("{} retired with its stage", gone.size()));
            break;
        }
        case SpawnOp::Kind::QuestExited: {
            if (op.quest == run.quest->id) break;  // the root's end closes the run below
            const auto* q = catalog_->quest(op.quest);
            if (q && q->cleanup_spawns_on_exit) {
                const auto gone = book_.quest_exited(id, op.quest);
                for (const auto& a : gone) sink_.retire(a);
                if (!gone.empty()) say(&run, fmt::format("{} retired with {}", gone.size(), q->name));
            }
            break;
        }
        }
    }
    if (!filtered_sets.empty()) {
        size_t n = 0;
        std::string by;
        for (const auto& [name, count] : filtered_sets) {
            n += count;
            by += fmt::format("{}{} x{}", by.empty() ? "" : ", ", name, count);
        }
        say(&run, fmt::format("{} set(s) stand nothing here: their filter does not admit this place ({})", n, by));
    }
    // M4c: the effects and alignments, in the order the lists gave them.
    for (const auto& op : fx.grants) grant(run, op);
    if (!run.hidden) {
        for (const auto& toast : fx.toasts) {
            if (!toast.to.empty()) sink_.toast(toast.to, run, toast.text, run.quest->leave_toast);
            else
                for (const auto& key : membership_.members(id)) sink_.toast(key, run, toast.text, run.quest->leave_toast);
        }
        // The stages' field-32 items: the new ones before the old ones go (StoneGroove pkt285, then pkt292).
        const auto& quests = run.quest_run->quests();
        for (const auto index : fx.started_runs)
            if (index < quests.size() && quests[index].stage()) {
                sink_.stage_opened(run, quests[index]);
                say(&run, fmt::format("stage {} opens", catalog_->quest(quests[index].quest)->name));
            }
        for (const auto index : fx.ended_runs)
            if (index < quests.size() && quests[index].stage()) {
                sink_.stage_closed(run, quests[index]);
                say(&run, fmt::format("stage {} closes ({})", catalog_->quest(quests[index].quest)->name,
                                      quest_status_name(quests[index].status)));
            }
        // A run that ends here sends its deletes instead (finish).
        if (!fx.root_ended) {
            if (!settle_hidden_cooldown(run)) publish(run, !fx.changed.empty());
        }
    }
    // Harbinger H1: harbinger_exterior p0 takes the run's own Exterior down once it is past P0.
    if (!fx.root_ended && run.exterior_group) settle_exterior(run);
    if (fx.root_ended) finish(id, outcome_of(run.quest_run->status()));
}

bool EventRuntime::settle_hidden_cooldown(EventRun& run) {
    if (run.hidden || !run.quest_run) {
        run.hidden_cooldown = false;
        return false;
    }
    bool any_completed = false;
    bool any_active = false;
    bool any_visible_or_chest = false;
    for (const auto& q : run.quest_run->quests()) {
        for (const auto& s : q.objectives) {
            if (s.completed) any_completed = true;
            if (!q.active() || !s.counting()) continue;
            any_active = true;
            const auto* o = catalog_->objective(s.id);
            if (!s.hidden || !o || o->type == WorldObjectiveType::ContainerReward || chest_markers(run, s.id))
                any_visible_or_chest = true;
        }
    }
    const bool entered = any_completed && any_active && !any_visible_or_chest &&
                         book_.alive(run.id) == 0 && book_.pending(run.id) == 0;
    if (entered && !run.hidden_cooldown) {
        run.hidden_cooldown = true;
        const auto leaves = membership_.close(run.id);
        std::vector<uint64_t> circles;
        for (const auto& [objective, m] : run.markers) circles.push_back(objective);
        for (const auto& change : leaves) {
            if (!circles.empty()) sink_.markers_removed(change.key, run, circles);
            sink_.left(change.key, run, catalog_->outcome_key(RunOutcome::Completed), run.quest->leave_toast,
                       change.sent);
        }
        run.markers.clear();
        run.flush_at.reset();
        run.flush_gone.clear();
        sink_.participants_changed(run);
        say(&run, fmt::format("entering hidden cooldown: cleared map circle and {} participant(s)", leaves.size()));
    } else if (!entered && run.hidden_cooldown) {
        run.hidden_cooldown = false;
        membership_.open(run.id, EventArea::of(run.location, run.centre, run.radius_cm));
        sink_.participants_changed(run);
    }
    return run.hidden_cooldown;
}

// ---- markers and the stage change ---------------------------------------------------------------------------------------

std::map<uint64_t, EventRun::Markers> EventRuntime::wanted_markers(const EventRun& run) {
    std::map<uint64_t, EventRun::Markers> out;
    if (run.hidden || !run.quest_run) return out;
    std::optional<std::vector<EventSpawnBook::Target>> targets;
    for (const auto& q : run.quest_run->quests()) {
        if (!q.active()) continue;
        for (const auto& s : q.objectives) {
            if (!s.counting()) continue;
            // Harbinger H8a: a Chest objective is hidden, and its chest's circle is drawn all the same.
            const bool chest = chest_markers(run, s.id);
            if (s.hidden && !chest) continue;
            const auto* o = catalog_->objective(s.id);
            // M4b: a DefendNPC objective's circles are its tracked members' (bDisableDynamicMarkers: none, 2.3.10).
            const bool defend = o && o->type == WorldObjectiveType::DefendNPC && o->defend &&
                                !o->defend->disable_dynamic_markers && !o->defend->sets.empty();
            if (!o || !o->markers ||
                (!defend && !chest &&
                 (o->type != WorldObjectiveType::Kill || !o->kill || o->kill->disable_dynamic_markers)))
                continue;
            // Drawn once: kept as drawn while the objective counts, whoever walks or dies (M2 wire review).
            if (const auto drawn = run.markers.find(s.id); drawn != run.markers.end()) {
                out[s.id] = drawn->second;
                continue;
            }
            if (!targets) targets = book_.targets(run.id);
            const auto* pool = run.sets ? run.sets->kills(s.id) : nullptr;
            std::vector<Vec3> points;
            for (const auto& target : *targets) {
                if (chest ? target.owner_quest != q.quest || target.owner_objective != s.id
                    : defend ? std::find(o->defend->sets.begin(), o->defend->sets.end(), target.set) ==
                                   o->defend->sets.end()
                             : (!pool || !pool->holds(target.set, target.entry_key)))
                    continue;
                std::optional<Vec3> now;
                if (!target.actor.empty()) now = sink_.actor_position(target.actor);
                points.push_back(now.value_or(target.at_cm));
            }
            out[s.id] = {q.quest, cluster_markers(points, *o->markers)};
        }
    }
    return out;
}

void EventRuntime::send_tracker(EventRun& run, const std::vector<uint64_t>& gone) {
    for (const auto& key : membership_.members(run.id)) {
        auto sent = membership_.sent(run.id, key);
        if (gone.empty()) sink_.progressed(key, run, sent);
        else sink_.tracker(key, run, sent, gone);
        membership_.remember_sent(run.id, key, std::move(sent));
    }
}

void EventRuntime::publish(EventRun& run, bool with_tracker) {
    // An objective's circles are drawn once, when it first has a target, and never sent again while it counts: retail
    // sent no field-3 change while Grem's boss fought 21.3 m from its circle for the whole 52 s boss phase, nor over
    // kill_many's eight kills in 18 s or next_phase's three (M2 wire review, PROVEN). The 10 m re-send this replaced
    // (DESIGN.md 2.3.10, critique 22) was INFERRED.
    constexpr double kStageFlushS = 0.4;  // pkt1294 at 14788 ms, pkt1327 at 15190 ms
    const auto wanted = wanted_markers(run);
    std::vector<uint64_t> added, gone;
    for (const auto& [objective, m] : wanted)
        if (!run.markers.count(objective) && !m.circles.empty()) added.push_back(objective);  // none yet: it waits
    for (const auto& [objective, m] : run.markers)
        if (!wanted.count(objective)) gone.push_back(objective);
    for (const auto objective : added) run.markers[objective] = wanted.at(objective);
    for (const auto objective : gone) run.markers.erase(objective);
    const auto members = membership_.members(run.id);
    for (const auto objective : added) {
        const auto& m = run.markers.at(objective);
        for (const auto& key : members) sink_.markers(key, run, m.quest, objective, m.circles);
        // Harbinger H8a: a Blood Hoard chest's circle stands in for retail's reward icon.
        if (chest_markers(run, objective))
            say_once(run, fmt::format("Approximation: {} -- {}", harbinger::kChestMarkerApproximation,
                                      harbinger::kChestMarkerNote));
    }
    for (const auto objective : added)  // one line each (Harbinger H8a: P3's three chests draw theirs together)
        say(&run, fmt::format("markers: {} ({} circle(s))", catalog_->objective(objective)->name,
                              run.markers.at(objective).circles.size()));
    if (members.empty()) {
        run.flush_at.reset();
        run.flush_gone.clear();
        return;
    }
    if (run.flush_at) {
        // The second half of a stage change waits: what changed since goes with it.
        run.flush_gone.insert(run.flush_gone.end(), gone.begin(), gone.end());
        return;
    }
    if (!added.empty() && (with_tracker || !gone.empty())) {
        run.flush_at = now() + kStageFlushS;
        run.flush_gone = gone;
        return;
    }
    if (with_tracker || !gone.empty()) send_tracker(run, gone);
}

void EventRuntime::flush_due(double t) {
    for (auto& [id, run] : runs_) {
        if (!run->flush_at || *run->flush_at > t) continue;
        run->flush_at.reset();
        const auto gone = std::move(run->flush_gone);
        run->flush_gone.clear();
        send_tracker(*run, gone);
    }
}

void EventRuntime::show_outcomes(double t) {
    // The success tick (WorldQuest::outcome): a stage's "Success" / "Failed" title row, which nothing in the data moves,
    // is shown succeeded or failed once the stage has run kOutcomeRowDelayS -- a change on a row the client already
    // holds. Only the tracker changes: the runtime's own state of the row, its rules, skip and the state file do not.
    if (!config_.outcome_title_rows) return;
    for (auto& [id, run] : runs_) {
        if (run->hidden || !run->quest_run) continue;
        bool shown = false;
        for (const auto& q : run->quest_run->quests()) {
            if (!q.active() || !q.stage() || run->outcome_shown.count(q.guid)) continue;
            const auto* def = catalog_->quest(q.quest);
            if (!def || def->outcome == WorldQuest::Outcome::None || t - q.started_at < kOutcomeRowDelayS) continue;
            run->outcome_shown.insert(q.guid);
            say(run.get(), fmt::format("stage {} \"{}\": its title row is shown {} (an outcome row; nothing in the data "
                                       "moves it)",
                                       def->name, def->title,
                                       def->outcome == WorldQuest::Outcome::Success ? "succeeded" : "failed"));
            shown = true;
        }
        if (shown && !run->flush_at) send_tracker(*run, {});  // a pending stage flush carries it instead
    }
}

void EventRuntime::finish(uint64_t id, RunOutcome outcome) {
    const auto it = runs_.find(id);
    if (it == runs_.end()) return;
    auto& run = *it->second;
    end_rewards(run);
    release(run, [](const EventRun::Grant&) { return true; }, "the run ended");
    // M4c: an AreaMapVariable the run set goes back to 0 at its end unless another live run of its level zone set it
    // too. Lawless PvP's own Cooldown stage sets Lawless_PvP_Zone_Active back to 0; a GM stop in Combat would leave it
    // at 1 for good, and no run there could start again (INFERRED).
    for (const auto& name : run.area_set) {
        const bool shared = std::any_of(runs_.begin(), runs_.end(), [&](const auto& other) {
            return other.first != id && other.second->level_zone == run.level_zone && other.second->area_set.count(name);
        });
        auto& vars = area_variables_[run.level_zone];
        const auto v = vars.find(name);
        if (shared || v == vars.end() || v->second == 0) continue;
        const auto* lz = catalog_->location(run.level_zone);
        say(&run, fmt::format("AreaMapVariable {} of level zone {} back to 0 (was {}): the run that set it ended", name,
                              lz ? lz->name : id_text(run.level_zone), v->second));
        v->second = 0;
    }
    const auto leaves = membership_.close(id);
    // A player whose own leave ended the run (its on_leave) is out of the membership already: they are told too, with
    // the Abandoned toast of their leave, or they would keep the tracker and the zone (review F2).
    const bool leaver = leaving_ && leaving_->run == id;
    if (!run.hidden) {
        std::vector<uint64_t> circles;
        for (const auto& [objective, m] : run.markers) circles.push_back(objective);
        if (leaver) {
            if (!circles.empty()) sink_.markers_removed(leaving_->key, run, circles);
            sink_.left(leaving_->key, run, catalog_->abandoned_key(), run.quest->leave_toast, leaving_->sent);
        }
        for (const auto& change : leaves) {
            if (!circles.empty()) sink_.markers_removed(change.key, run, circles);
            sink_.left(change.key, run, catalog_->outcome_key(outcome), run.quest->leave_toast, change.sent);
        }
        run.markers.clear();
        run.flush_at.reset();
    }
    // The creatures go after the toast and the tracker's deletes: retail's Arbor Overrun expiry sent Event_Toast_Expired
    // and the quest's deletes first and destroyed its creatures 77-170 ms later (reference trace;
    // the delay itself is not made: both go in this call, in that order).
    const auto gone = book_.close(id);
    for (const auto& a : gone) sink_.retire(a);
    // Harbinger H3a: whatever end it came to (Victory, a stop, a failure), its actors go back to their defaults -- the
    // doors closed, every VFX off, no build-up -- so nothing of this run is left on them. State only: nothing is sent.
    // Retail's lists never do this (kActorsEndNote): said as the approximation it is.
    if (harbinger::is_master(*run.event)) {
        const auto was = harbinger::describe(run.actors, now());
        const bool moved = !harbinger::at_defaults(run.actors);
        say_once(run, std::string(harbinger::kActorsEndNote));
        harbinger::reset(run.actors);
        say(&run, fmt::format("its actors back to their defaults (Harbinger H3a; state only, nothing sent): {}{}",
                              harbinger::describe(run.actors, now()), moved ? "; they were: " + was : ""));
    }
    const auto ending = ending_of(*catalog_, *run.quest_run, outcome);
    run.won = ending.won;
    sink_.run_closed(run);
    say(&run, fmt::format("ends ({}): {} creatures retired, {} players leave; nothing stands for it again -- {}",
                          outcome_name(outcome), gone.size(), leaves.size() + (leaver ? 1 : 0), ending.text));
    runs_.erase(it);
    dirty_ = true;
}

// ---- the server's hooks ------------------------------------------------------------------------------------------------

void EventRuntime::catch_up(uint64_t id, double t) {
    const auto it = runs_.find(id);
    if (it == runs_.end()) return;
    WorldQuestEffects fx;
    it->second->quest_run->advance(t, fx);
    if (!fx_empty(fx)) apply(id, fx);
}

void EventRuntime::catch_up_all(double t) {
    std::vector<uint64_t> ids;
    for (const auto& [id, run] : runs_) ids.push_back(id);
    for (const auto id : ids) catch_up(id, t);
}

void EventRuntime::tick() {
    const double t = now();
    catch_up_all(t);
    // Harbinger H1: exterior_always_on stands the three Exteriors once, the first tick the stand gate allows.
    if (all_day_wanted() && all_day_.empty() && !all_day_given_up_) stand_exterior_all_day();
    auto out = book_.tick(t, config_.stand_budget_per_tick);
    for (const auto& line : out.said) say(nullptr, line);
    std::map<uint64_t, std::vector<std::string>> batches;
    for (auto& stand : out.stands) {
        const auto* r = run(stand.run);
        // Harbinger H8a: a Blood Hoard chest stands as harbinger_chests says, or not at all.
        if (stand.blood_hoard && !ready_blood_hoard(stand)) continue;
        if (!sink_.stand(stand)) {
            book_.stand_failed(stand.actor_id);
            say(r, fmt::format("{} ({}) could not stand; its slot is down", stand.actor_id, stand.class_name));
            // Harbinger H7a: Lobby A's Hoarder mix drew its chest prop, which has no Blueprint.
            if (const auto it = runs_.find(stand.run); it != runs_.end() && harbinger::is_master(*it->second->event) &&
                                                       stand.class_name == harbinger::kHoarderPropClass)
                say_once(*it->second, fmt::format("Approximation: {} -- {}", harbinger::kHoarderPropApproximation,
                                                  harbinger::kHoarderPropNote));
            continue;
        }
        if (stand.blood_hoard)
            say(r, fmt::format("Blood Hoard chest {} ({}) stands at ({:.0f}, {:.0f}, {:.0f}) as {} (harbinger_chests "
                               "{}; ICD {}, PID {}); nothing opens it yet (H8b)",
                               stand.actor_id, stand.class_name, stand.at_cm.x, stand.at_cm.y, stand.at_cm.z,
                               stand.open_class_path.substr(stand.open_class_path.rfind('.') + 1),
                               harbinger::chest_mode_word(chest_mode()), id_text(stand.interact.component_def),
                               id_text(stand.interact.interaction)));
        if (stand.stand > 1)
            say(r, fmt::format("respawn {} {} at ({:.0f}, {:.0f}, {:.0f})", stand.actor_id, stand.class_name,
                               stand.at_cm.x, stand.at_cm.y, stand.at_cm.z));
        else
            batches[stand.run].push_back(stand.actor_id);
    }
    for (const auto& [id, actors] : batches)
        say(run(id), fmt::format("stood {}: {} .. {}", actors.size(), actors.front(), actors.back()));
    // M4b: the DefendNPC trackers, once a second (a death asks at once: note_death).
    {
        constexpr double kDefendCheckS = 1;
        std::vector<uint64_t> due;
        for (const auto& [id, r] : runs_)
            if (t - r->defend_checked_at >= kDefendCheckS) due.push_back(id);
        for (const auto id : due) check_defence(id, t);
    }
    for (const auto& a : out.retire) {
        sink_.retire(a);
        say(nullptr, fmt::format("corpse {} retired after {} s", a, config_.corpse_s));
    }
    // The stage changes' second halves, the outcome rows due, then every 2 s the circles of an objective that had no
    // target until now.
    flush_due(t);
    show_outcomes(t);
    constexpr double kMarkerCheckS = 2;
    for (auto& [id, run] : runs_) {
        if (run->hidden || t - run->markers_checked_at < kMarkerCheckS) continue;
        run->markers_checked_at = t;
        publish(*run, false);
    }
    run_schedule();
    if (dirty_ || (scheduler_ && scheduler_->changed())) save_state();
}

void EventRuntime::settle(const std::string& key, double x, double y, bool alive, std::optional<double> z) {
    // What is due before this step happens first: a run whose timer ran out since the last combat pass ends while the
    // player is still in it, so a walk-out at that moment gets the end's toast and deletes (review F2).
    catch_up_all(now());
    if (const auto character = sink_.character_of(key); character && !character->empty()) {
        for (auto& [id, run] : runs_) {
            if (const auto store = run->reward_stores.find(*character); store != run->reward_stores.end())
                store->second.last_key = key;
        }
    }
    const auto changes = membership_.settle(key, x, y, alive, z);
    for (const auto& change : changes) {
        const auto it = runs_.find(change.run);
        if (it == runs_.end()) continue;
        auto& run = *it->second;
        if (!change.joined) {
            leave_run(run, change);
            continue;
        }
        if (!run.hidden) {
            auto sent = sink_.joined(key, run, catalog_->started_key(), run.quest->join_toast);
            membership_.remember_sent(run.id, key, std::move(sent));
            // The circles already up, after the join's bunch.
            for (const auto& [objective, m] : run.markers) sink_.markers(key, run, m.quest, objective, m.circles);
        }
        sink_.participants_changed(run);
        send_count(membership_, sink_, run, key);
        say(&run, fmt::format("{} joins ({} in it)", key, membership_.count(run.id)));
        WorldQuestEffects fx;
        const double t = now();
        run.quest_run->advance(t, fx);
        run.quest_run->join(key, t, fx);
        apply(run.id, fx);
        if (const auto live = runs_.find(change.run); live != runs_.end())
            grant_active_rewards_on_join(*live->second, key);
    }
}

void EventRuntime::leave_run(EventRun& run, const EventMembership::Change& change) {
    const auto id = run.id;
    WorldQuestEffects fx;
    const double t = now();
    run.quest_run->advance(t, fx);
    run.quest_run->leave(change.key, t, fx);
    {
        // An end in this apply (the leaver's on_leave) tells the leaver too (finish).
        struct Clear {
            const EventMembership::Change*& p;
            ~Clear() { p = nullptr; }
        } clear{leaving_};
        leaving_ = &change;
        apply(id, fx);
    }
    const auto live_it = runs_.find(id);
    if (live_it == runs_.end()) return;  // it ended: the end sent the leaver its toast and deletes
    // M4c: what the run put on the leaver and its on_leave list left on comes off (INFERRED, DESIGN.md 2.3.8).
    release(*live_it->second, [&](const EventRun::Grant& g) { return g.key == change.key; }, change.key + " left");
    const EventRun* still = live_it->second.get();
    if (!still->hidden) {
        std::vector<uint64_t> circles;
        for (const auto& [objective, m] : still->markers) circles.push_back(objective);
        if (!circles.empty()) sink_.markers_removed(change.key, *still, circles);
        sink_.left(change.key, *still, catalog_->abandoned_key(), still->quest->leave_toast, change.sent);
    }
    sink_.participants_changed(*still);
    send_count(membership_, sink_, *still, change.key);
    say(still, fmt::format("{} leaves: {}{} ({} in it)", change.key, leave_reason_name(change.reason),
                           change.reason == LeaveReason::LeaveButton ? ", and may not rejoin this run" : "",
                           membership_.count(id)));
}

bool EventRuntime::leave_request(const std::string& key, const EventGuid& instance) {
    if (instance.zero()) return false;
    uint64_t id = 0;
    for (const auto& [each, run] : runs_) {
        for (const auto& q : run->quest_run->quests()) {
            if (q.guid == instance) id = each;
            for (const auto& s : q.objectives)
                if (s.guid == instance) id = each;
        }
        if (id) break;
    }
    if (!id) return false;
    // A timer due before the press ends the run first, the presser still in it: they get the end (review F2).
    catch_up(id, now());
    auto it = runs_.find(id);
    if (it == runs_.end()) return true;
    if (const auto change = membership_.leave_request(key, id)) leave_run(*it->second, *change);
    else say(it->second.get(), fmt::format("{} pressed Leave Event but is not in it", key));
    return true;
}

void EventRuntime::disconnect(const std::string& key) {
    for (const auto id : membership_.disconnect(key))
        if (const auto it = runs_.find(id); it != runs_.end()) {
            auto& r = *it->second;
            // M4c: what the run put on them comes off; a rejoin's on_join puts it on again.
            release(r, [&](const EventRun::Grant& g) { return g.key == key; }, key + " disconnected");
            sink_.participants_changed(r);
            send_count(membership_, sink_, r, key);
            say(&r, fmt::format("{} disconnects ({} in it)", key, membership_.count(id)));
        }
}

// ---- M4c: effects and alignments on the participants ------------------------------------------------------------------

void EventRuntime::say_once(EventRun& run, const std::string& line) {
    if (run.said_once.insert(line).second) say(&run, line);
}

void EventRuntime::grant(EventRun& run, const GrantOp& op) {
    const auto targets = [&]() -> std::vector<std::string> {
        if (!op.who.empty()) return {op.who};
        return membership_.members(run.id);
    };
    const auto held = [&](const std::string& key, uint64_t effect, uint64_t alignment) {
        return std::find_if(run.grants.begin(), run.grants.end(), [&](const EventRun::Grant& g) {
            return g.key == key && g.effect == effect && g.alignment == alignment;
        });
    };
    switch (op.kind) {
    case GrantOp::Kind::Cleanup:
        release(run,
                [&](const EventRun::Grant& g) { return g.quest_index == op.quest_index && g.objective == op.objective; },
                fmt::format("{} ended (bCleanupActionsOnComplete)", catalog_->objective(op.objective)
                                                                         ? catalog_->objective(op.objective)->name
                                                                         : id_text(op.objective)));
        return;
    case GrantOp::Kind::ApplyEffect:
    case GrantOp::Kind::RemoveEffect: {
        if (op.effect.context != "Player") {
            // Lawless PvP's Effect_NodeWar_TerritoryControl_ImbuedEffect is for the population (WorldPopOnly); it has
            // no stat modifier and no tag, and what it shows is UNKNOWN.
            say_once(run, fmt::format("Approximation: {} {} is for the population (context {}, {}); not built, skipped",
                                      op.kind == GrantOp::Kind::ApplyEffect ? "ApplyEffect" : "RemoveEffect",
                                      op.effect.name, op.effect.context.empty() ? "None" : op.effect.context,
                                      op.effect.pop_filter));
            return;
        }
        for (const auto& key : targets()) {
            const auto it = held(key, op.effect.id, 0);
            if (op.kind == GrantOp::Kind::ApplyEffect) {
                if (it != run.grants.end()) continue;  // the run gave it already
                const bool taken = sink_.effect_on(key, run, op.effect.id);
                run.grants.push_back({key, op.effect.id, 0, op.quest_index, op.objective, taken});
                say(&run, fmt::format("{} on {}{}", op.effect.name, key,
                                      taken ? "" : " (the server did not put it on: kept, not taken off later)"));
            } else {
                if (it == run.grants.end()) continue;
                if (it->taken) sink_.effect_off(key, run, op.effect.id);
                run.grants.erase(it);
                say(&run, fmt::format("{} off {}", op.effect.name, key));
            }
        }
        return;
    }
    case GrantOp::Kind::SetAlignment: {
        if (!op.groups.empty()) {
            std::string groups;
            for (const auto& g : op.groups) groups += (groups.empty() ? "" : ", ") + g;
            say_once(run, fmt::format("SetAlignment for participation group(s) {}: every participant (the group "
                                      "AutoJoins with no requirement)",
                                      groups));
        }
        for (const auto& key : targets())
            for (const auto alignment : op.alignments) {
                if (held(key, 0, alignment) != run.grants.end()) continue;
                const bool taken = sink_.alignment_on(key, run, alignment);
                run.grants.push_back({key, 0, alignment, op.quest_index, op.objective, taken});
                if (taken) say(&run, fmt::format("alignment {} on {}", id_text(alignment), key));
                else
                    say_once(run, fmt::format("Approximation: alignment {} is kept for the run only: the server carries "
                                              "Combatant alone (the PvP flag's run hold, D21)",
                                              id_text(alignment)));
            }
        return;
    }
    }
}

void EventRuntime::release(EventRun& run, const std::function<bool(const EventRun::Grant&)>& which,
                           const std::string& why) {
    size_t n = 0;
    for (auto it = run.grants.begin(); it != run.grants.end();) {
        if (!which(*it)) {
            ++it;
            continue;
        }
        if (it->taken) {
            if (it->effect) sink_.effect_off(it->key, run, it->effect);
            else sink_.alignment_off(it->key, run, it->alignment);
        }
        it = run.grants.erase(it);
        ++n;
    }
    if (n) say(&run, fmt::format("{} effect(s) and alignment(s) taken off: {}", n, why));
}

void EventRuntime::record_contributor(EventRun& run, const std::string& key) {
    if (key.empty()) return;
    run.contributors.insert(key);
    if (const auto character = sink_.character_of(key); character && !character->empty())
        run.contributor_characters.insert(*character);
}

void EventRuntime::note_contribution(const std::string& actor_id, const std::string& key) {
    if (key.empty() || !is_event_actor(actor_id)) return;
    const auto info = book_.actor(actor_id);
    if (!info || info->object) return;
    if (const auto it = runs_.find(info->run); it != runs_.end()) {
        if (membership_.member(it->second->id, key)) record_contributor(*it->second, key);
    }
    if (info->set) {
        for (auto& [other_id, other] : runs_) {
            if (other_id != info->run && other->borrowed_sets.count(info->set) &&
                membership_.member(other->id, key))
                record_contributor(*other, key);
        }
    }
}

bool EventRuntime::note_death(const std::string& actor_id, const std::vector<std::string>& credited) {
    if (!is_event_actor(actor_id)) return false;
    const double t = now();
    const auto info = book_.died(actor_id, t);
    if (!info) return false;
    const auto it = runs_.find(info->run);
    if (it != runs_.end()) {
        auto& run = *it->second;
        const auto id = run.id;
        bool by_member = false;
        for (const auto& member_key : credited)
            if (membership_.member(run.id, member_key)) {
                by_member = true;
                record_contributor(run, member_key);
            }
        WorldQuestEffects fx;
        run.quest_run->advance(t, fx);
        bool counted = false;
        if (by_member) {
            const auto set = info->set;
            const auto key = info->entry_key;
            const auto sets = run.sets;
            counted = run.quest_run->kill(
                t, [&](uint64_t objective) {
                    const auto* pool = sets ? sets->kills(objective) : nullptr;
                    return pool && pool->holds(set, key);
                },
                fx);
        }
        // M4b: the trackers, at once, whoever killed it: a defended NPC that dies ends its objective (2.3.9).
        run.defend_checked_at = t;
        const bool tracked = run.quest_run->defend(t, defend_census(run), fx);
        if (by_member)
            say(&run, fmt::format("{} dies{}", actor_id, counted || tracked ? "" : " (no objective counts it)"));
        else
            say(&run, fmt::format("{} dies; {}", actor_id,
                                  tracked ? "a DefendNPC objective tracks it (no participant killed or hurt it)"
                                          : "not counted: no participant killed or hurt it"));
        // #1916: Prevent uncredited NoRespawn deaths (e.g. Innocent Favor's 20/20 Highwaymen killed during the
        // settle window or from outside the event circle) from mathematically soft-locking an active Kill objective.
        // Harbinger H5a's commander (`kCommanderSet`) explicitly stays spent on uncredited death.
        if (!by_member && !tracked && info->set != harbinger::kCommanderSet && run.sets) {
            constexpr double kUncreditedRefillSeconds = 15.0;
            bool short_of_mobs = false;
            for (const auto& q : run.quest_run->quests()) {
                if (!q.active()) continue;
                for (const auto& s : q.objectives) {
                    if (!s.counting()) continue;
                    const auto* o = catalog_->objective(s.id);
                    if (!o || o->type != WorldObjectiveType::Kill || o->count <= s.count) continue;
                    const auto* pool = run.sets->kills(s.id);
                    if (!pool || !pool->holds(info->set, info->entry_key)) continue;
                    const size_t remaining = static_cast<size_t>(o->count - s.count);
                    const size_t available = book_.available_for(
                        run.id, [&](uint64_t set, uint32_t entry_key) { return pool->holds(set, entry_key); });
                    if (available < remaining) {
                        short_of_mobs = true;
                        break;
                    }
                }
                if (short_of_mobs) break;
            }
            if (short_of_mobs && book_.schedule_uncredited_refill(actor_id, t + kUncreditedRefillSeconds)) {
                say(&run, fmt::format("{} uncredited death left Kill objective short: scheduled {:.0f}s safety refill",
                                      actor_id, kUncreditedRefillSeconds));
                dirty_ = true;
            }
        }
        apply(id, fx);
        // Harbinger H5a: P2's commander dead with its death not counted -- NoRespawn, so P2_Slay waits out its timer. No
        // effect marked the state dirty: marked here, so the next tick writes the dead slot and a crash keeps it spent.
        if (auto* live = info->set == harbinger::kCommanderSet ? this->run(id) : nullptr)
            if (const auto spent = commander_spent(*live); !spent.empty()) {
                say(live, spent);
                dirty_ = true;
            }
    } else if (info->run == kAllDayExteriorRun) {
        say(nullptr, fmt::format("{} dies (the all-day Harbinger Exterior)", actor_id));
    }
    // #1071: the runs that borrowed this creature's set count it as their own. Harbinger H1: so does the live Harbinger
    // of the region whose all-day Exterior (exterior_always_on) it stood in -- a creature of no run.
    std::vector<uint64_t> borrowers;
    for (const auto& [other_id, other] : runs_)
        if (other_id != info->run && other->borrowed_sets.count(info->set)) borrowers.push_back(other_id);
    for (const auto other_id : borrowers) {
        const auto o = runs_.find(other_id);
        if (o == runs_.end()) continue;
        auto& other = *o->second;
        bool other_by_member = false;
        for (const auto& member_key : credited)
            if (membership_.member(other.id, member_key)) {
                other_by_member = true;
                record_contributor(other, member_key);
            }
        WorldQuestEffects other_fx;
        other.quest_run->advance(t, other_fx);
        const auto set = info->set;
        const auto key = info->entry_key;
        const auto sets = other.sets;
        if (other_by_member &&
            other.quest_run->kill(
                t, [&](uint64_t objective) {
                    const auto* pool = sets ? sets->kills(objective) : nullptr;
                    return pool && pool->holds(set, key);
                },
                other_fx))
            say(&other, info->run == kAllDayExteriorRun
                            ? fmt::format("{} dies (the all-day Exterior); counted", actor_id)
                            : fmt::format("{} dies (stood by run {}); counted", actor_id, info->run));
        // Its trackers of the borrowed set, at once, whoever killed it (defend_census counts the lender's slots).
        other.defend_checked_at = t;
        other.quest_run->defend(t, defend_census(other), other_fx);
        apply(other_id, other_fx);
    }
    if (book_.schedule_respawn(actor_id, t))
        say(run(info->run), fmt::format("slot {} of {} waits to stand again", info->slot, actor_id));
    // Harbinger H5b2: a commander's Void Wardens go with its death (INFERRED).
    retire_summoned(actor_id, "their summoner died");
    return true;
}

// ---- Harbinger H5b2: a commander's Void Wardens ------------------------------------------------------------------------

EventRuntime::Result EventRuntime::summon(const std::string& summoner, const EventSummon& what,
                                          const std::vector<EventSpot>& spots,
                                          const std::vector<std::string>& approximations) {
    Result result;
    const auto run_id = run_of_actor_id(summoner);
    const auto found = run_id ? runs_.find(*run_id) : runs_.end();
    auto* owner = found != runs_.end() ? found->second.get() : nullptr;
    if (!config_.harbinger_wardens || !config_.harbinger_commander_kits) {
        result.message = fmt::format("{} summons no {}: config/world-events.json {} is off", summoner, what.class_name,
                                     config_.harbinger_wardens ? "harbinger_commander_kits (which harbinger_wardens needs)"
                                                               : "harbinger_wardens");
        say(owner, result.message);
        return result;
    }
    std::string why;
    const auto queued = book_.summon(summoner, what, spots, now(), &why);
    if (!queued) {
        result.message = fmt::format("{} summons no {}: {}", summoner, what.class_name, why);
        say(owner, result.message);
        return result;
    }
    if (owner)
        for (const auto& line : approximations) say_once(*owner, line);
    const auto& first = spots.front().at_cm;
    result.ok = true;
    result.run = run_id.value_or(0);
    result.message = fmt::format("{} summons {} {} at level {} (the first at ({:.0f}, {:.0f}, {:.0f})); they stand at "
                                 "the next tick", summoner, queued, what.class_name, what.level, first.x, first.y,
                                 first.z);
    say(owner, result.message);
    return result;
}

size_t EventRuntime::retire_summoned(const std::string& summoner, std::string_view why) {
    const size_t before = book_.summoned(summoner);
    const auto gone = book_.retire_summoned(summoner);
    for (const auto& a : gone) sink_.retire(a);
    if (before) {
        const auto run_id = run_of_actor_id(summoner);
        const auto found = run_id ? runs_.find(*run_id) : runs_.end();
        say(found != runs_.end() ? found->second.get() : nullptr,
            fmt::format("{}'s {} summoned creature(s) go ({} up): {}", summoner, before, gone.size(), why));
    }
    return before;
}

bool EventRuntime::note_deed(const std::string& key, WorldObjectiveType type, uint64_t id, uint32_t n) {
    const double t = now();
    const auto names = [id](const WorldObjective& o) {
        if (!o.deed || (o.deed->ids.empty() && o.deed->items.empty())) return true;
        return std::find(o.deed->ids.begin(), o.deed->ids.end(), id) != o.deed->ids.end() ||
               std::find(o.deed->items.begin(), o.deed->items.end(), id) != o.deed->items.end();
    };
    std::vector<uint64_t> ids;
    for (const auto& [each, run] : runs_)
        if (membership_.member(each, key)) ids.push_back(each);
    bool counted = false;
    for (const auto each : ids) {
        const auto it = runs_.find(each);
        if (it == runs_.end()) continue;
        auto& run = *it->second;
        WorldQuestEffects fx;
        run.quest_run->advance(t, fx);
        if (run.quest_run->credit(t, type, n, names, fx)) {
            counted = true;
            record_contributor(run, key);
            say(&run, fmt::format("{}: {} {} x{} counted", key, deed_name(type), id_text(id), n));
        }
        apply(each, fx);
    }
    return counted;
}

// ---- M3: the reward and its chest ----------------------------------------------------------------------------------------

void EventRuntime::set_reward_design(const stats::StatDesignData* stats, const items::ItemDefinitionCatalog* items,
                                     std::vector<items::GlintTier> glint) {
    reward_inputs_.design = stats;
    reward_inputs_.items = items;
    reward_inputs_.glint = std::move(glint);
}

void EventRuntime::roll_reward(EventRun& run, size_t index) {
    if (!config_.reward_chests || run.rewards.count(index)) return;
    const auto& quests = run.quest_run->quests();
    if (index >= quests.size()) return;
    const auto& q = quests[index];
    const auto* quest = catalog_->quest(q.quest);
    if (!quest || quest->rewards.empty()) return;
    EventQuestReward r;
    r.quest_guid = q.guid;
    r.created_ticks = event_ticks(q.started_at + wall_offset());  // the items' CreationTime: the quest's start (R1)
    r.seed = reward_seed(options_.seed, run.id, q.quest, index, q.guid);
    r.roll = roll_event_reward(reward_inputs_, q.quest, quest->rewards, quest->level, r.seed);
    say(&run, fmt::format("{} rolls its reward: {}", quest->name, r.roll.text(reward_inputs_.items)));
    // A NodeActivity band the operator file gives no amount (reward_node_xp null) pays nothing: said once a run.
    for (const auto& note : r.roll.notes)
        if (note.starts_with("NodeActivity")) say_once(run, "node XP not paid: " + note);
    run.rewards.emplace(index, std::move(r));
}

std::string EventRuntime::reward_owner_key(const std::string& key) const {
    if (const auto character = sink_.character_of(key); character && !character->empty()) return *character;
    return key;
}

EventRuntime::RewardGrantResult EventRuntime::grant_reward_to_member(EventRun& run, size_t index, uint64_t objective,
                                                                     const std::string& key, bool require_contribution,
                                                                     bool log_skip) {
    const auto& quests = run.quest_run->quests();
    if (index >= quests.size()) return RewardGrantResult::AlreadyHad;
    const auto& q = quests[index];
    const auto* o = catalog_->objective(objective);
    const std::string name = o ? o->name : id_text(objective);
    const auto rolled = run.rewards.find(index);
    const std::string what = rolled != run.rewards.end()
                                 ? rolled->second.roll.text(reward_inputs_.items)
                                 : std::string("nothing (its quest names no reward table)");
    const auto character = sink_.character_of(key);
    const bool has_character = character && !character->empty();
    const std::string owner = has_character ? *character : key;

    // Once per owner (character id when known, else connection key) and quest instance, however often the stage comes.
    if (const auto had = run.reward_stores.find(owner); had != run.reward_stores.end() && had->second.quests.count(index)) {
        if (has_character) {
            had->second.last_key = key;
            if (!had->second.granted_key.empty() && had->second.granted_key != key && log_skip)
                say(&run, fmt::format("reward stage {}: {} is not given it again: its character {} was given it on "
                                      "another connection",
                                      name, key, *character));
        }
        return RewardGrantResult::AlreadyHad;
    }
    if (require_contribution) {
        const bool contributed =
            run.contributors.count(key) != 0 || (has_character && run.contributor_characters.count(*character) != 0);
        if (!contributed) {
            if (log_skip) say(&run, fmt::format("reward stage {}: {} skipped (no contribution)", name, key));
            return RewardGrantResult::SkippedNoContribution;
        }
    }
    // Guard against duplicate grants per character across connections.
    if (has_character) {
        if (!run.quests_given_to[*character].insert(index).second) {
            if (log_skip)
                say(&run, fmt::format("reward stage {}: {} is not given it again: its character {} was given it on "
                                      "another connection",
                                      name, key, *character));
            return RewardGrantResult::AlreadyHad;
        }
    }
    auto& store = run.reward_stores[owner];
    store.last_key = key;
    store.granted_key = key;
    store.character_owned = has_character;
    store.quests.insert(index);
    EventPlayerReward reward;
    if (rolled != run.rewards.end()) {
        reward = player_reward(rolled->second.roll, rolled->second.quest_guid, owner, rolled->second.created_ticks);
    } else {
        reward.key = owner;
        reward.quest = q.quest;
        reward.quest_guid = q.guid;
    }
    const size_t first = store.slots.size();
    store.add(reward);
    sink_.reward_given(key, run, store.given.back(), first);
    say(&run, fmt::format("reward stage {}: {} is given {}", name, key, what));
    return RewardGrantResult::Given;
}

void EventRuntime::grant_active_rewards_on_join(EventRun& run, const std::string& key) {
    if (!config_.reward_chests || !run.quest_run) return;
    const auto& quests = run.quest_run->quests();
    for (size_t index = 0; index < quests.size(); ++index) {
        const auto& q = quests[index];
        if (!q.active()) continue;
        for (const auto& s : q.objectives) {
            if (!s.counting()) continue;
            const auto* o = catalog_->objective(s.id);
            if (!o || o->type != WorldObjectiveType::ContainerReward) continue;
            grant_reward_to_member(run, index, s.id, key, /*require_contribution=*/true, /*log_skip=*/false);
            break;  // at most one reward grant per quest instance
        }
    }
}

void EventRuntime::reward_stage(EventRun& run, size_t index, uint64_t objective, bool require_contribution) {
    if (!config_.reward_chests) return;
    const auto& quests = run.quest_run->quests();
    if (index >= quests.size()) return;
    const auto* o = catalog_->objective(objective);
    const std::string name = o ? o->name : id_text(objective);
    const auto members = membership_.members(run.id);
    size_t given = 0;
    size_t skipped = 0;
    for (const auto& key : members) {
        const auto result = grant_reward_to_member(run, index, objective, key, require_contribution, /*log_skip=*/true);
        if (result == RewardGrantResult::Given) ++given;
        else if (result == RewardGrantResult::SkippedNoContribution) ++skipped;
    }
    if (members.empty()) say(&run, fmt::format("reward stage {}: no participant to give", name));
    else if (!given && skipped == members.size())
        say(&run, fmt::format("reward stage {}: no contributing participant to give", name));
    else if (!given)
        say(&run, fmt::format("reward stage {} again: each participant was given this quest's reward already", name));
}

void EventRuntime::end_rewards(EventRun& run) {
    const bool backpack = config_.reward_unclaimed == "backpack";
    for (auto& [owner, store] : run.reward_stores) {
        const auto left = store.stacks();
        if (left.empty()) continue;
        const std::string& notify_key = store.last_key.empty() ? owner : store.last_key;
        // Do not deliver a character's unclaimed stacks to a different character logged in on the same IP:port.
        const auto current_char = sink_.character_of(notify_key);
        const bool wrong_character =
            store.character_owned && current_char && !current_char->empty() && *current_char != owner;
        if (!wrong_character) sink_.reward_unclaimed(notify_key, run, left, backpack);
        say(&run, fmt::format("{} leaves {} unclaimed: {}", notify_key, stacks_text(left, reward_inputs_.items),
                              backpack ? "given to the backpack (reward_unclaimed backpack)"
                                       : "dropped (reward_unclaimed drop; retail's rule is UNKNOWN)"));
        for (auto& s : store.slots) s.reset();
    }
}

EventRuntime::ChestOpen EventRuntime::open_chest(const std::string& key, const std::string& actor_id,
                                                 std::optional<Vec3> at, bool dead, bool open_here) {
    ChestOpen out;
    ChestPress press;
    press.on = config_.reward_chests;
    press.open_here = open_here;
    press.dead = dead;
    const double t = now();
    EventRun* run = nullptr;
    const auto actor = book_.actor(actor_id);
    double busy_s = 0;
    if (actor) {
        out.run = actor->run;
        press.chest = actor->chest;
        press.blood_hoard = actor->blood_hoard;  // Harbinger H8a: it stands; its channel is H8b's
        press.standing = true;
        press.reach_cm = actor->interact.reach_cm();
        busy_s = actor->interact.busy_s;
        for (const auto& r : actor->interact.responses)
            out.max_reward_distance_cm = std::max(out.max_reward_distance_cm, r.max_reward_distance_cm);
        if (const auto it = runs_.find(actor->run); it != runs_.end()) {
            run = it->second.get();
            press.run_open = !book_.closed(actor->run);
            if (const auto* q = run->quest_run->quest(actor->owner_quest); q && q->active())
                if (const auto* s = q->objective(actor->owner_objective)) press.objective_active = s->counting();
        }
        const auto where = sink_.actor_position(actor_id).value_or(actor->at_cm);
        if (at) press.distance_cm = std::hypot(at->x - where.x, at->y - where.y, at->z - where.z);
        if (run)
            if (const auto last = run->chest_opened_at.find(key); last != run->chest_opened_at.end())
                press.busy = t - last->second < busy_s;
    } else {
        press.chest = is_event_actor(actor_id);  // the book let it go: a chest gone with its quest or run
    }
    out.refusal = decide_chest_open(press);
    const std::string distance = press.distance_cm ? fmt::format("{:.0f} cm", *press.distance_cm) : "unknown";
    if (out.refusal != ChestRefusal::None) {
        out.why = std::string(chest_refusal_name(out.refusal));
        say(run, fmt::format("{} presses {}: refused, {} (distance {}, reach {:g} cm)", key, actor_id, out.why, distance,
                             press.reach_cm));
        return out;
    }
    run->chest_opened_at[key] = t;
    const auto store = run->reward_stores.find(reward_owner_key(key));
    if (store != run->reward_stores.end()) {
        store->second.last_key = key;
        out.slots = store->second.slots;
    }
    const auto held = store != run->reward_stores.end() ? store->second.stacks() : std::vector<EventRewardStack>{};
    say(run, fmt::format("{} opens {} ({}): {}", key, actor_id, distance,
                         held.empty() ? std::string("their reward storage is empty (not given at the reward stage, or "
                                                    "all taken; retail's answer is UNKNOWN)")
                                      : stacks_text(held, reward_inputs_.items)));
    return out;
}

std::optional<std::string> EventRuntime::reward_access_refusal(const std::string& key, const RewardAccess& via) const {
    if (via.chest.empty()) return std::string("no press of a reward chest opened their reward window");
    const auto actor = book_.actor(via.chest);
    if (!actor || !actor->chest) return fmt::format("the chest {} their window was opened at no longer stands", via.chest);
    const auto it = runs_.find(actor->run);
    if (it == runs_.end() || book_.closed(actor->run))
        return fmt::format("the chest {} their window was opened at is of a run that has ended", via.chest);
    if (!it->second->chest_opened_at.count(key)) return fmt::format("they did not open the chest {}", via.chest);
    double max_cm = 0;
    for (const auto& r : actor->interact.responses) max_cm = std::max(max_cm, r.max_reward_distance_cm);
    if (max_cm <= 0) return std::nullopt;  // the data sets none: no reach to hold to
    if (!via.at) return std::string("where they stand is not known");
    const auto where = sink_.actor_position(via.chest).value_or(actor->at_cm);
    const double d = std::hypot(via.at->x - where.x, via.at->y - where.y, via.at->z - where.z);
    if (d > max_cm)
        return fmt::format("they stand {:.0f} cm from the chest {}, past its {:g} cm (MaxRewardAccessDistance)", d,
                           via.chest, max_cm);
    return std::nullopt;
}

std::optional<EventRewardStack> EventRuntime::take_reward(const std::string& key, uint64_t run_id, size_t slot,
                                                          const RewardAccess& via) {
    const auto it = runs_.find(run_id);
    if (it == runs_.end()) {
        say(nullptr, fmt::format("{} takes slot {} of run {}: refused, the run has ended", key, slot, run_id));
        return std::nullopt;
    }
    auto& run = *it->second;
    // M3 integration review F2: a take needed nothing but the store -- no press, no reach, no chest standing.
    if (const auto why = reward_access_refusal(key, via)) {
        say(&run, fmt::format("{} takes slot {}: refused, {}", key, slot, *why));
        return std::nullopt;
    }
    const auto store = run.reward_stores.find(reward_owner_key(key));
    if (store != run.reward_stores.end()) store->second.last_key = key;
    auto taken = store != run.reward_stores.end() ? store->second.take(slot) : std::nullopt;
    if (!taken) {
        say(&run, fmt::format("{} takes slot {}: refused, {}", key, slot,
                              store == run.reward_stores.end() ? "they were given nothing" : "the slot is empty"));
        return std::nullopt;
    }
    say(&run, fmt::format("{} takes slot {}: {} ({} left)", key, slot, stacks_text({*taken}, reward_inputs_.items),
                          store->second.held()));
    run.takes_unsettled.insert(key);  // settle_take notes the claim once the bags have had it
    return taken;
}

bool EventRuntime::put_back_reward(const std::string& key, uint64_t run_id, size_t slot, const EventRewardStack& stack) {
    const auto it = runs_.find(run_id);
    if (it == runs_.end()) return false;
    auto& run = *it->second;
    const auto store = run.reward_stores.find(reward_owner_key(key));
    const bool back = store != run.reward_stores.end() && store->second.put_back(slot, stack);
    say(&run, fmt::format("{} puts {} back in slot {}{}", key, stacks_text({stack}, reward_inputs_.items), slot,
                          back ? "" : ": refused, the slot is not empty or not theirs"));
    return back;
}

const EventRewardStore* EventRuntime::reward_store(const std::string& key, uint64_t run_id) const {
    const auto it = runs_.find(run_id);
    if (it == runs_.end()) return nullptr;
    const auto store = it->second->reward_stores.find(reward_owner_key(key));
    return store == it->second->reward_stores.end() ? nullptr : &store->second;
}

std::optional<bool> EventRuntime::reward_claimed(const std::string& key, uint64_t run_id) const {
    const auto* store = reward_store(key, run_id);
    if (!store) return std::nullopt;
    // A take resets its slot and never erases it, so `slots` is every stack the store was given.
    return !store->slots.empty() && store->held() == 0;
}

bool EventRuntime::note_reward_claimed(const std::string& key, const std::string& character, uint64_t run_id) {
    if (character.empty() || reward_claimed(key, run_id) != true) return false;
    return runs_.at(run_id)->rewards_claimed_by.insert(character).second;
}

std::set<uint64_t> EventRuntime::settle_take(const std::string& key, const std::string& character) {
    std::set<uint64_t> gone;
    for (auto& [id, run] : runs_) {
        if (!run->takes_unsettled.erase(key)) continue;
        note_reward_claimed(key, character, id);
        if (chest_hidden_from(key, character, id)) gone.insert(id);
    }
    return gone;
}

bool EventRuntime::chest_hidden_from(const std::string& key, const std::string& character, uint64_t run_id) const {
    const auto it = runs_.find(run_id);
    if (it == runs_.end()) return false;
    ChestViewer viewer;
    viewer.hide_claimed = config_.reward_chest_claimed == "hide";
    viewer.character_known = !character.empty();
    viewer.claimed = viewer.character_known && it->second->rewards_claimed_by.count(character) != 0;
    const EventRewardStore* store = nullptr;
    if (!character.empty()) {
        if (const auto s = it->second->reward_stores.find(character); s != it->second->reward_stores.end()) {
            store = &s->second;
        } else if (const auto sink_char = sink_.character_of(key); !sink_char || sink_char->empty()) {
            if (const auto s = it->second->reward_stores.find(key); s != it->second->reward_stores.end())
                store = &s->second;
        }
    } else {
        store = reward_store(key, run_id);
    }
    if (store) {
        viewer.given = store->slots.size();
        viewer.held = store->held();
    }
    return decide_chest_hidden(viewer);
}

std::optional<EventPlayerReward> EventRuntime::quest_reward(const EventRun& run, const QuestRun& quest,
                                                            std::string_view key) const {
    const auto& quests = run.quest_run->quests();
    const auto owner = reward_owner_key(std::string(key));
    for (size_t i = 0; i < quests.size(); ++i) {
        if (&quests[i] != &quest) continue;
        const auto it = run.rewards.find(i);
        if (it == run.rewards.end()) return std::nullopt;
        return player_reward(it->second.roll, it->second.quest_guid, owner, it->second.created_ticks);
    }
    return std::nullopt;
}

// ---- views -------------------------------------------------------------------------------------------------------------

std::string EventRuntime::stage_text(const EventRun& run) const {
    std::string out;
    const double t = sink_.synchronized_seconds();
    for (const auto& q : run.quest_run->quests()) {
        if (!q.active()) continue;
        for (const auto& s : q.objectives) {
            if (!s.counting()) continue;
            const auto* o = catalog_->objective(s.id);
            if (!o) continue;
            std::string part = o->text.empty() ? o->name : o->text;
            if (o->type == WorldObjectiveType::Kill) part += fmt::format(" {}/{}", s.count, o->count);
            if (const auto end = run.quest_run->ends_at(s)) part += fmt::format(", {:.0f} s left", std::max(0.0, *end - t));
            out += (out.empty() ? "" : "; ") + part;
        }
    }
    return out.empty() ? "no stage counting" : out;
}

std::vector<std::string> EventRuntime::status(std::string_view name) const {
    std::vector<std::string> out;
    const double t = sink_.synchronized_seconds();
    const auto line_of = [&](const EventRun& run) {
        return fmt::format("{} run {}: {}. Alive {}, waiting to stand {}, corpses {}. Players {}. Started {:.0f} s ago.{}",
                           run.event->name, run.id, stage_text(run), book_.alive(run.id), book_.pending(run.id),
                           book_.corpses(run.id), membership_.count(run.id), t - run.started_at,
                           harbinger::is_master(*run.event) ? harbinger_status(run) : std::string());
    };
    // Harbinger H1: the all-day Exterior (exterior_always_on), a creature population of no run.
    const auto all_day_line = [&] {
        std::string counts;
        size_t total = 0;
        for (const auto& [region, queued] : all_day_) {
            counts += fmt::format("{}{} {}", counts.empty() ? "" : ", ", region, queued);
            total += queued;
        }
        return fmt::format("The all-day Harbinger Exterior (exterior_always_on): {} slots ({}); alive {}, waiting to stand "
                           "{}, corpses {}.",
                           total, counts, book_.alive(kAllDayExteriorRun), book_.pending(kAllDayExteriorRun),
                           book_.corpses(kAllDayExteriorRun));
    };
    if (name.empty()) {
        for (const auto& [id, run] : runs_) out.push_back(line_of(*run));
        if (!all_day_.empty()) out.push_back(all_day_line());
        if (out.empty()) out.push_back("No world event runs.");
        return out;
    }
    Result result;
    const auto* event = resolve(name, result);
    if (!event) return {result.message};
    // Every live run of it: an event that runs once per level zone (Lawless PvP) may have one in each.
    for (const auto& [id, run] : runs_)
        if (run->event == event) out.push_back(line_of(*run));
    // M4c review issue 2: the level zones a restart's cooldown holds back, whether its other level zones run or not.
    std::string cooling;
    for (const auto& [key, wall] : zone_not_before_)
        if (key.first == event->quest && wall > sink_.wall_seconds()) {
            const auto* lz = catalog_->location(key.second);
            cooling += fmt::format(" In {} it cools down for {:.0f} s more.", lz ? lz->name : id_text(key.second),
                                   wall - sink_.wall_seconds());
        }
    const bool all_day = harbinger::is_master(*event) && !all_day_.empty();
    if (!out.empty()) {
        if (!cooling.empty()) out.push_back(event->name + ":" + cooling);
        if (all_day) out.push_back(all_day_line());
        return out;
    }
    std::string line = fmt::format("{} is idle (mode {}).", event->name, config_.mode(event->name));
    if (const auto nb = not_before_wall(event->quest); nb && *nb > sink_.wall_seconds())
        line += fmt::format(" It cools down for {:.0f} s more.", *nb - sink_.wall_seconds());
    if (all_day) return {line + cooling, all_day_line()};
    return {line + cooling};
}

std::vector<std::string> EventRuntime::list(std::string_view text) const {
    std::vector<std::string> out;
    const auto found = catalog_->named(text);
    for (const auto& e : catalog_->events()) {
        if (!text.empty() && std::find(found.begin(), found.end(), &e) == found.end()) continue;
        std::string state = "idle";
        for (const auto& [id, run] : runs_)
            if (run->event == &e) state = fmt::format("running as run {}: {}", id, stage_text(*run));
        const auto types = catalog_->unsupported_types(e);
        out.push_back(fmt::format("{} \"{}\": mode {}, {} slot(s), {}{}{}", e.name, e.title, config_.mode(e.name),
                                  e.slots.size(), e.gm_only.empty() ? "" : "GM only, ", state,
                                  types.empty() ? "" : " (not run yet)"));
    }
    if (out.empty()) out.push_back("No world event matches.");
    return out;
}

std::vector<std::string> EventRuntime::info(std::string_view name) const {
    Result result;
    const auto* event = resolve(name, result);
    if (!event) return {result.message};
    std::vector<std::string> out;
    out.push_back(fmt::format("{} \"{}\" ({}, {}), mode {}.", event->name, event->title, event->kind, event->origin,
                              config_.mode(event->name)));
    // M4d (DESIGN.md 4.1): why it runs by GM start only, from the data (make_world_events.py `gm_only`).
    if (!event->gm_only.empty()) out.push_back("GM only: " + event->gm_only + ".");
    // D10: whether its stages' own Timeouts end them, and whether that is the event's own switch or the file's.
    if (config_.enforces_stage_timeout(event->name) != config_.enforce_stage_timeout)
        out.push_back(fmt::format("Its stage Timeouts {} (its own enforce_stage_timeout, config/world-events.json; the "
                                  "file's is {}).",
                                  config_.enforces_stage_timeout(event->name)
                                      ? "end a stage only when nothing else can end the run -- no participant and no "
                                        "objective timer running (the server's safety net, an approximation; D10 as "
                                        "revised 2026-11-23); while a timer runs or a player takes part its own timers "
                                        "and predicates end it"
                                      : "are not enforced",
                                  config_.enforce_stage_timeout ? "true" : "false"));
    for (const auto& key : event->slots)
        if (const auto* s = catalog_->slot(key)) {
            const auto* l = catalog_->location(s->location);
            out.push_back(fmt::format("Slot {}: cron \"{}\" ({}), at {}, radius {:.0f} cm{}.", key, s->cron,
                                      s->realm_time ? "realm time" : "wall clock",
                                      l ? (l->display.empty() ? l->name : l->display) : id_text(s->location),
                                      s->marker_radius_cm,
                                      s->closed() ? "; closed: its EndTime is not after its StartTime and bNoEndTime "
                                                    "is false, so the schedule never starts it (INFERRED; a GM start "
                                                    "works)"
                                                  : ""));
        }
    // M4b review issue 7: the numbers `!worldevent stage <event> <n>` takes (a name with a space in it is not one word).
    if (const auto* root = catalog_->quest(event->quest); root && !root->objectives.empty()) {
        std::string numbers;
        for (size_t i = 0; i < root->objectives.size(); ++i) {
            const auto* d = catalog_->objective(root->objectives[i]);
            numbers += fmt::format("{}{} {}", i ? "; " : "", i + 1, d ? d->name : id_text(root->objectives[i]));
        }
        out.push_back("Stages for !worldevent stage <event> <n>: " + numbers + ".");
    }
    // Harbinger H0 (the owner's decisions of 2026-11-13).
    if (harbinger::is_master(*event)) {
        out.push_back(fmt::format("Harbinger (H0): a GM starts it in one region, never the schedule (mode {}) -- "
                                  "!worldevent start harbinger {}, or its place number (1 JUN, 2 SAN, 3 TUR); `here` "
                                  "is refused; !worldevent goto harbinger <region> lands 10 m beside that region's "
                                  "Void Gate.",
                                  config_.mode(event->name), harbinger::region_choices()));
        std::string phases;
        for (const auto phase : {harbinger::Phase::P0, harbinger::Phase::P1, harbinger::Phase::P2, harbinger::Phase::P3,
                                 harbinger::Phase::Victory}) {
            const auto objective = harbinger::phase_objective(phase);
            int number = 0;
            for (const auto& c : harbinger::core_objectives())
                if (c.id == objective) number = c.stage;
            phases += fmt::format("{}{} (stage {}, {})", phases.empty() ? "" : ", ", harbinger::phase_word(phase), number,
                                  catalog_->objective(objective) ? catalog_->objective(objective)->name
                                                                 : id_text(objective));
        }
        out.push_back("Phases for !worldevent stage harbinger <phase>: " + phases +
                      ". Each succeeds the phase the run is in, then the next, in turn, up to the one named; never "
                      "back.");
        out.push_back("Warning: a raw !worldevent stage harbinger <n> jumps as for any event -- it stops every other "
                      "counting root objective without its actions, the Void Gate (59, "
                      "GBL_EVT_HAR_MSTR_CORE_VoidGate_VFX) and the P0-P3 gate (60, GBL_EVT_HAR_MSTR_CORE_P0-P3) with "
                      "them, and no phase's own rule leads on from there; use the phase words.");
        std::string core;
        for (const auto& c : harbinger::core_objectives()) core += fmt::format("{}{} {}", core.empty() ? "" : "; ", c.stage, c.name);
        out.push_back(fmt::format("Approximation: only its core runs here -- {}, and the stages they start. The other "
                                  "{} root objectives (the corruption spread) are never activated, their numbers are "
                                  "refused by stage, and its lists that name one do nothing.",
                                  core,
                                  catalog_->quest(event->quest)
                                      ? catalog_->quest(event->quest)->objectives.size() - harbinger::core_objectives().size()
                                      : 0));
        out.push_back(fmt::format("One Harbinger a realm day: HarbingerLockout = {} now; harbinger_lockout {} "
                                  "(config/world-events.json){}.",
                                  world_variable("HarbingerLockout"), config_.harbinger_lockout ? "true" : "false",
                                  config_.harbinger_lockout ? "" : ": the lockout is not checked at a start"));
        // Harbinger H7a: the plan's D14 row, at its offset read as a world position (make_world_events.py).
        out.push_back(fmt::format("Approximation: {} -- Turquoise Sea's Lobby B entry {} (set {}) has a world position "
                                  "for its in-set offset; it stands there, about 26 m from the Lobby B socket, not at "
                                  "its placement's point plus it, 15 km away (INFERRED: the spot its designer meant; "
                                  "what retail does with it is UNKNOWN). The first floor under that point is a "
                                  "pillar's top (SM_RitualPit_Pillar), about 11 m over Lobby B's floor and the rest of "
                                  "its set: whether players can reach it there is UNKNOWN.",
                                  harbinger::kAbsoluteOffsetApproximation, harbinger::kTurStrayKey,
                                  id_text(harbinger::kTurStraySet)));
        // Harbinger H4: P1's three waves.
        std::string steps;
        for (const auto& w : harbinger::waves())
            steps += fmt::format("{}a {:.0f} s countdown, then {} (kill {}: {} stand, {} of them counted)",
                                 steps.empty() ? "" : "; ", w.timer_s, w.name, w.kills, w.entries, w.counted);
        out.push_back(fmt::format("P1 (H4): {}; each wave fails after 3600 s, and its failure fails P1, so the run goes "
                                  "to Victory (this server's rule, INFERRED: no wave has a failure list); its dead stand "
                                  "again after 600 s (13 of Wave2's after 575-625 s). Each wave stands at its core's Pop "
                                  "socket, {:.0f} cm over the Void Gate; `status harbinger` shows the count.",
                                  steps, harbinger::kPopOverGateCm));
        out.push_back(fmt::format("Approximation: {} -- {}", harbinger::kLeftoversApproximation,
                                  harbinger::kLeftoversNote));
        out.push_back(fmt::format("Approximation: Jundark's waves stand at its Pop socket "
                                  "EVT_GBL_HARB_JUN_CORE_VoidGate_Pop (t367 {}), taken by its name: it is tagged "
                                  "HarbingerEvent.Harbinger + HarbingerEvent.VoidGate, not the VoidGate parent's "
                                  "AncientPop + VoidGate, so retail's data finds no socket for them (the plan's D13).",
                                  id_text(harbinger::kJunPopSocket)));
        // Harbinger H5a: P2's commander.
        std::string bosses;
        for (const auto& c : harbinger::commanders())
            bosses += fmt::format("{}{} {} ({}, entry {}) at its Commander socket (t367 {}), its loot {}",
                                  bosses.empty() ? "" : "; ", c.region, c.name, c.class_name, c.key, id_text(c.socket),
                                  c.loot_name);
        out.push_back(fmt::format("P2 (H5a): a {:.0f} s countdown, then kill the region's Ancient Commander within {:.0f} "
                                  "s -- {}; level 28, NoRespawn, its corpse rolling its class's tables and then its "
                                  "population asset's. Its kill succeeds P2: VoidGate_Explode (5 s) and P3; the timeout "
                                  "fails P2: VoidGate_Explode and Victory (60 s, then completed). A death no participant "
                                  "killed or hurt counts for nothing and the commander never stands again, nor once "
                                  "despawned: P2 then fails at its timer (`status harbinger` says so); go on with "
                                  "!worldevent stage harbinger p3.",
                                  harbinger::kP2TimerS, harbinger::kP2SlayS, bosses));
        // Harbinger H7a: P3's lobbies.
        std::string lobbies;
        for (const auto& region : harbinger::regions()) {
            std::string counts, rares;
            for (const auto& l : harbinger::lobbies()) {
                if (l.region != region.code) continue;
                counts += fmt::format("{}{} {}", counts.empty() ? "" : "/", l.letter, l.entries);
                // Two entries drawing one rare (SAN A's Emprisa) is PROVEN by the data; that retail lets both stand
                // at once is UNKNOWN (H7a review).
                const char* note = l.rare_always        ? " (always)"
                                   : l.rare_entries > 1 ? " (two entries: two can stand at once here; whether retail "
                                                          "lets them is UNKNOWN)"
                                                        : "";
                rares += fmt::format("{}{} {}{}", rares.empty() ? "" : "; ", l.letter, l.rare, note);
            }
            lobbies += fmt::format("{}{} {} (rares {})", lobbies.empty() ? "" : "; ", region.code, counts, rares);
        }
        out.push_back(fmt::format(
            "P3 (H7a): P3_Spawns stands the region's three lobbies -- {}; level {}, each dead one standing again after "
            "{:.0f} s (Lobby B's Ancient Lord {:.0f} s, Lobby A's Hoarders {:.0f} s). Each named rare is a 1-in-4 class "
            "choice by weight, the Lords' their only one; the lobbies' NamedKill objectives are never activated (as "
            "retail), so a rare's kill counts for nothing more. P3 lasts {:.0f} s of loot, then {:.0f} s to evacuate; "
            "the lobbies go as it ends (and at a stop). `status harbinger` shows each lobby's count and the rares up.",
            lobbies, harbinger::kLobbyLevel, harbinger::kLobbyRefillS, harbinger::kLordRefillS,
            harbinger::kHoarderRefillS, harbinger::kP3LootS, harbinger::kP3EvacuateS));
        out.push_back(fmt::format("Approximation: {} -- {}.", harbinger::kHoarderPropApproximation,
                                  harbinger::kHoarderPropNote));
        // Harbinger H8a: P3's Blood Hoard chests.
        std::string where;
        for (const auto& region : harbinger::regions()) {
            std::string sockets;
            for (const auto& c : harbinger::chests())
                if (c.region == region.code)
                    sockets += fmt::format("{}{} {}", sockets.empty() ? "" : ", ", c.letter, id_text(c.socket));
            where += fmt::format("{}{} {}", where.empty() ? "" : "; ", region.code, sockets);
        }
        const auto mode = chest_mode();
        out.push_back(fmt::format(
            "P3 chests (H8a): each Chest objective (A, B, C; hidden, optional, held) stands its Blood Hoard chest at "
            "P3's start at its Chest socket -- {}; an object with its own ICD and PID ({:.0f} s channel), harbinger_chests "
            "{} ({}), {}; nothing opens one yet (a press is refused and logged: H8b). They go as P3 ends and at a stop.",
            where, harbinger::kChestChannelS, harbinger::chest_mode_word(mode),
            mode == harbinger::ChestMode::Off  ? "none stands"
            : mode == harbinger::ChestMode::Own ? "as EVT_GLB_0000_BloodHoard_Chest_C"
                                                : "as Event_RewardCache_KaelarRVR_C",
            mode == harbinger::ChestMode::Off ? "no circle (none stands)"
            : config_.harbinger_chest_markers ? "a 5000 cm circle on the map at each (harbinger_chest_markers)"
                                              : "no circle (harbinger_chest_markers false)"));
        if (mode == harbinger::ChestMode::Own)
            out.push_back(fmt::format("Approximation: {} -- {}.", harbinger::kChestOwnApproximation,
                                      harbinger::kChestOwnNote));
        else if (mode == harbinger::ChestMode::StandIn)
            out.push_back(fmt::format("Approximation: {} -- {}.", harbinger::kChestStandInApproximation,
                                      harbinger::kChestStandInNote));
        if (mode != harbinger::ChestMode::Off)
            out.push_back(
                fmt::format("Approximation: {} -- {}.", harbinger::kChestYawApproximation, harbinger::kChestYawNote));
        if (mode != harbinger::ChestMode::Off && config_.harbinger_chest_markers)
            out.push_back(fmt::format("Approximation: {} -- {}.", harbinger::kChestMarkerApproximation,
                                      harbinger::kChestMarkerNote));
    }
    for (const auto& node : event->tree) {
        const auto* q = catalog_->quest(node.quest);
        if (!q) continue;
        for (const auto o : q->objectives) {
            const auto* d = catalog_->objective(o);
            if (!d) continue;
            out.push_back(fmt::format("  {} {} \"{}\": {}{}{}{}", d->type_name, d->name, d->text,
                                      d->type == WorldObjectiveType::Kill ? fmt::format("count {}", d->count)
                                      : d->type == WorldObjectiveType::DefendNPC
                                          ? fmt::format("defends {} set(s), count {}{}",
                                                        d->defend ? d->defend->sets.size() : 0, d->count,
                                                        WorldQuestRun::health_tracker(*d) ? " (their health)" : "")
                                          : std::string(),
                                      d->timeout_s > 0 ? fmt::format(" timer {:.0f} s ({})", d->timeout_s,
                                                                     d->succeed_on_timeout ? "succeeds" : "fails")
                                                       : "",
                                      d->awake ? ", awake" : "", d->completes_quest ? ", completes the quest" : ""));
        }
    }
    // Its sets, with their counts, levels, respawn rules and classes (DESIGN.md 2.6, 5.1 #20; trial F3).
    std::string error;
    // The area its first slot's run takes part in: its legacy EventTracker, or why the place's is kept.
    if (!event->trackers.empty()) {
        const auto* slot = event->slots.empty() ? nullptr : catalog_->slot(event->slots.front());
        const auto* loc = catalog_->location(slot ? slot->location : event->place);
        const Vec3 centre = loc ? loc->map_location.value_or(loc->origin.value_or(Vec3{})) : Vec3{};
        const auto sets = catalog_->stands_creatures(*event) ? sets_.get(event->name) : nullptr;
        out.push_back("Area" + std::string(slot ? " (its first slot)" : "") + ": " +
                      tracker_area(*event, slot, sets.get(), centre,
                                   EventArea::of(loc, centre, slot && slot->marker_radius_cm > 0 ? slot->marker_radius_cm
                                                                                                  : 20000))
                          .line +
                      ".");
    } else {
        out.push_back("Area: the place's extents and its marker circle (no legacy EventTracker of the same name).");
    }
    if (const auto sets = sets_.get(event->name, &error)) {
        for (const auto& [id, set] : sets->sets()) {
            int32_t low = 0, high = 0;
            std::map<std::string, size_t> rules, classes;
            for (const auto& e : set.entries) {
                low = low ? std::min(low, e.level_min) : e.level_min;
                high = std::max(high, e.level_max);
                ++rules[respawn_text(e.respawn)];
                for (const auto& c : e.classes) ++classes[c.class_name + (c.blueprint ? "" : " (no Blueprint)")];
            }
            out.push_back(fmt::format("  Set {} {}: {} {}, level {}-{}; respawn {}; classes {}.", id_text(id), set.name,
                                      set.entries.size(), set.entries.size() == 1 ? "entry" : "entries", low, high,
                                      counted(rules), counted(classes)));
        }
        // M4a: what this server does in place of retail, or leaves out.
        for (const auto& node : event->tree) {
            const auto* q = catalog_->quest(node.quest);
            if (!q) continue;
            if (q->timeout_assumed)
                out.push_back(fmt::format("  Approximation: stage {} \"{}\" has no Timeout and nothing of its own can "
                                          "end it; it succeeds after {:.0f} s, the Timeout of the other Anvil events' "
                                          "title-only Success stages (INFERRED).",
                                          q->name, q->title, q->timeout_s));
            else if (q->ends_only_on_timeout)
                out.push_back(fmt::format("  Stage {} \"{}\" ends on its own {:.0f} s Timeout: nothing else of it can.",
                                          q->name, q->title, q->timeout_s));
            if (q->outcome != WorldQuest::Outcome::None)
                out.push_back(fmt::format("  Deviation: stage {} \"{}\": its title row is shown {} {:g} s after it opens; "
                                          "nothing in the data moves it{}.",
                                          q->name, q->title,
                                          q->outcome == WorldQuest::Outcome::Success ? "succeeded" : "failed",
                                          kOutcomeRowDelayS,
                                          config_.outcome_title_rows ? "" : " (off: outcome_title_rows is false)"));
            for (const auto o : q->objectives) {
                const auto* d = catalog_->objective(o);
                if (d && d->holds_at_once)
                    out.push_back(fmt::format("  Approximation: {} has the editor's empty rule and no timer; it holds "
                                              "when it activates (INFERRED).",
                                              d->name));
                if (d && d->timer_from_count)
                    out.push_back(fmt::format("  Approximation: {} \"{}\" counts {} with no timer; it runs as a {} s "
                                              "timer that succeeds (INFERRED from its text).",
                                              d->name, d->text, d->count, d->count));
                const auto* pool = d && d->type == WorldObjectiveType::Kill ? sets->kills(o) : nullptr;
                if (pool && !pool->approximation.empty())
                    out.push_back(fmt::format("  Approximation: Kill {} \"{}\": {} ({} entries).", d->name, d->text,
                                              pool->note, pool->pool.size()));
            }
        }
        std::set<std::string> left_out;
        for (const auto& [id, set] : sets->sets())
            for (const auto& e : set.entries)
                if (!e.object())  // a reward chest or a Blood Hoard chest stands as an object (H8a)
                    for (const auto& c : e.classes)
                        if (!c.blueprint) left_out.insert(c.class_name);
        if (!left_out.empty()) {
            std::string names;
            for (const auto& n : left_out) names += (names.empty() ? "" : ", ") + n;
            out.push_back("  Left out (no Blueprint this server can stand; a prop, an NPC or an interactable): " + names +
                          ".");
        }
        size_t from_landscape = 0;
        for (const auto& p : sets->placements())
            if (p.anchor_kind == "place_origin" && !p.entries.empty()) ++from_landscape;
        if (from_landscape)
            out.push_back(fmt::format("  {} placement(s) at their place's origin stand from the landscape under each "
                                      "point (the origin's height is no ground's).",
                                      from_landscape));
        // Harbinger H0b: the population filters its sets and entries name, and the places each admits.
        if (!sets->filters().empty())
            out.push_back("  Population filters (t124): a filtered set or entry stands only at a place its filter "
                          "admits -- the place's origin inside one of the filter's zones of influence (INFERRED, "
                          "Harbinger H0b); a filter with no zone admits every place:");
        for (const auto& [fid, f] : sets->filters()) {
            size_t on_sets = 0, on_entries = 0;
            for (const auto& [sid, set] : sets->sets()) {
                on_sets += set.filter == fid;
                for (const auto& e : set.entries) on_entries += e.filter == fid;
            }
            std::string admits;
            for (const auto p : f.places) {
                const auto* l = catalog_->location(p);
                admits += (admits.empty() ? "" : ", ") + (l ? l->name : id_text(p));
            }
            if (f.zones.empty()) admits = "every place";
            else if (admits.empty()) admits = "none of its places: what it filters never stands";
            std::string unread;
            for (const auto& u : f.unread) unread += (unread.empty() ? "" : ", ") + u;
            out.push_back(fmt::format("    {} on {} set(s) and {} entr{}: admits {}{}.", f.text(), on_sets, on_entries,
                                      on_entries == 1 ? "y" : "ies", admits,
                                      unread.empty() ? "" : "; not judged here: " + unread));
        }
        // Harbinger H1: the Exterior and P0's bar.
        if (harbinger::is_master(*event)) {
            const auto mode = exterior_mode();
            std::string groups, skipped;
            for (const auto& [code, ext] : sets->exteriors()) {
                std::vector<std::string> names;
                harbinger::exterior_placements(ext, *sets, harbinger::ExteriorMode::All, 0, &names);
                const auto* region = harbinger::region_of_word(code);
                const auto* l = region ? catalog_->location(region->location) : nullptr;
                groups += fmt::format("{}{} (t361 {}): {} placements, {} entries{}{}", groups.empty() ? "" : "; ",
                                      ext.group_name, id_text(ext.group), ext.placements.size(), ext.entries(),
                                      names.empty() ? "" : fmt::format(", {} with no Blueprint", names.size()),
                                      l && l->extents ? fmt::format(", {} outside its box",
                                                                    harbinger::entries_outside(ext, *l->extents))
                                                      : std::string());
                for (const auto& n : names) skipped += (skipped.empty() ? "" : ", ") + n;
            }
            out.push_back(fmt::format(
                "  Harbinger (H1): the Exterior -- {}. harbinger_exterior {} ({}); exterior_always_on {} ({}).", groups,
                harbinger::exterior_mode_word(mode),
                mode == harbinger::ExteriorMode::All    ? "every placement stands with a run, to its end"
                : mode == harbinger::ExteriorMode::Half ? "every second placement stands with a run, to its end"
                : mode == harbinger::ExteriorMode::P0   ? "every placement stands with a run, retired once it is past P0"
                                                        : "none stands: P0's bar cannot fill",
                config_.exterior_always_on ? "true" : "false",
                config_.exterior_always_on ? "all three stand from the first tick until the server stops; a run counts "
                                             "its region's and stands none"
                                           : "only a run stands its region's, the owner's Q1"));
            out.push_back("  harbinger_exterior is read at start-up, and a run a restart resumes takes it too: off, or p0 "
                          "past P0, retires the Exterior its book brought back; half retires every second placement of "
                          "one saved under all or p0; all, or p0 in P0, stands the placements one saved under half "
                          "lacks.");
            const auto* bar = catalog_->objective(harbinger::kP0Bar);
            const auto* kill = catalog_->objective(harbinger::kP0Kill);
            const auto* pool = sets->kills(harbinger::kP0Kill);
            out.push_back(fmt::format("  Approximation: P0's bar -- each {} deaths of the run's own creatures a "
                                      "participant killed or hurt (P0_Kill's ALL(character): {} entries of its sets, the "
                                      "Exterior's among them) +1 assault, {} to fill it within {:.0f} s; retail's own "
                                      "area rule is UNKNOWN.",
                                      kill ? kill->count : 5, pool ? pool->pool.size() : 0,
                                      bar && bar->criterion ? bar->criterion->value : 100, bar ? bar->timeout_s : 18000.0));
            if (!skipped.empty())
                out.push_back("  Approximation: the Exterior's " + skipped +
                              " is skipped: no Blueprint this server can stand (a prop, L1).");
        }
        if (const auto why = cannot_be_done(*event, *sets))
            out.push_back("  Can never be done here: " + *why +
                          "; the schedule does not start it, and a GM's start needs force.");
        // M4b review issue 5: a reward stage whose quest names no reward table gives nothing (the data's: Ravens,
        // Kingfish, Prismarium, Pyrespire, the Clay Chamber); retail's reward for them is UNKNOWN.
        for (const auto& node : event->tree) {
            const auto* q = catalog_->quest(node.quest);
            if (!q || !q->rewards.empty()) continue;
            for (const auto o : q->objectives)
                if (const auto* d = catalog_->objective(o); d && d->type == WorldObjectiveType::ContainerReward) {
                    out.push_back(fmt::format("  Reward: {} names no reward table, so its reward stage {} gives nothing "
                                              "(the data's; retail's reward UNKNOWN).",
                                              q->name, d->name));
                    break;
                }
        }
        // M4b (DESIGN.md 2.3.9).
        for (const auto& [objective, why] : held_trackers(*event, sets.get()))
            out.push_back(catalog_->objective(objective)->type == WorldObjectiveType::Interact
                              ? fmt::format("  Held Interact {}: {}; it never resolves by itself, its other actions "
                                            "still apply.",
                                            catalog_->objective(objective)->name, why)
                              : fmt::format("  Held DefendNPC tracker {}: {}; it never resolves by itself, its timer "
                                            "and other actions still apply (rule 2.3.9).",
                                            catalog_->objective(objective)->name, why));
        bool defends = false;
        for (const auto& node : event->tree)
            if (const auto* q = catalog_->quest(node.quest))
                for (const auto o : q->objectives)
                    if (const auto* d = catalog_->objective(o); d && d->type == WorldObjectiveType::DefendNPC)
                        defends = true;
        if (defends)
            out.push_back("  Approximation: a DefendNPC objective whose tracked members are all gone fails if it has "
                          "on_failure actions and succeeds otherwise (rule 2.3.9, INFERRED).");
    } else {
        out.push_back("  No sets: " + error + ".");
    }
    const auto types = catalog_->unsupported_types(*event);
    for (const auto& t : types) out.push_back("  Not run yet: " + t + " objectives.");
    // M4c: its place with no slot, its level-zone key, and what its lists put on the participants.
    if (event->place) {
        const auto* l = catalog_->location(event->place);
        out.push_back(fmt::format("  Place (no calendar slot): {}, radius 20000 cm (INFERRED); a GM starts it.",
                                  l ? (l->display.empty() ? l->name : l->display) : id_text(event->place)));
    }
    if (zoned(*event))
        out.push_back("  One run per level zone (D2, INFERRED): its activation reads an AreaMapVariable of its place's "
                      "level zone; name a run by its number when several are live.");
    std::map<std::string, size_t> grants, skipped;
    // Harbinger H3a: the Master's Blueprint functions by class (those its core runs) and those that never run here.
    const bool master = harbinger::is_master(*event);
    std::map<std::string, size_t> actor_calls;
    size_t actor_idle = 0;
    const auto core = harbinger::core_quests(*event);
    for (const auto& node : event->tree) {
        const auto* q = catalog_->quest(node.quest);
        if (!q) continue;
        std::vector<std::pair<uint64_t, const WorldActionLists*>> lists{{0, &q->actions}};
        for (const auto o : q->objectives)
            if (const auto* d = catalog_->objective(o)) lists.push_back({o, &d->actions});
        for (const auto& [owner, l] : lists)
            for (const auto trigger : kTriggers)
                for (const auto& a : (*l)[trigger]) {
                    if ((a.type == WorldActionType::ApplyEffect || a.type == WorldActionType::RemoveEffect) && a.effect)
                        ++(a.effect->context == "Player" ? grants : skipped)[a.type_name + " " + a.effect->name];
                    else if (a.type == WorldActionType::SetAlignment)
                        for (const auto al : a.alignments)
                            ++(al == kCombatantAlignment ? grants : skipped)["SetAlignment " + id_text(al)];
                    else if (a.type == WorldActionType::ExecuteNPCBlueprintFunction && master) {
                        const auto* f = a.npc_function
                                            ? harbinger::actor_function(harbinger::parse_command(a.npc_function->command).function)
                                            : nullptr;
                        const bool runs_here = core.count(node.quest) &&
                                               (!owner || !harbinger::left_out(*event, node.quest, owner));
                        if (f && f->actor != harbinger::Actor::Geyser && runs_here)
                            ++actor_calls[std::string(f->class_name)];
                        else
                            ++actor_idle;
                    } else if (a.type == WorldActionType::Other || a.type == WorldActionType::ExecuteNPCBlueprintFunction)
                        ++skipped[a.type_name];
                }
    }
    if (!actor_calls.empty() || actor_idle) {
        size_t n = 0;
        for (const auto& [name, count] : actor_calls) n += count;
        out.push_back(fmt::format("  Actor functions (ExecuteNPCBlueprintFunction, Harbinger H3a): {} its core runs, kept "
                                  "as each run's actor state ({}) and shown in `status`; {} never run here (the spread's "
                                  "geysers). {}.",
                                  n, counted(actor_calls), actor_idle, harbinger::kActorsNote));
    }
    if (!grants.empty())
        out.push_back("  On the participants (off when they leave, when the objective that gave it ends, or at the "
                      "end): " + counted(grants) + ".");
    if (!skipped.empty())
        out.push_back("  Approximation: not built, skipped (said once a run): " + counted(skipped) + ".");
    return out;
}

// ---- the state file ----------------------------------------------------------------------------------------------------

std::optional<double> EventRuntime::cooldown_end(const EventRun& run) const {
    // A cooldown stage (D8b): every objective counting is a reward or a Custom rule, and at least one has a timer;
    // the latest timer is the end. What stands for it -- Arbor Overrun's chest and vendor over its 21600 s reward --
    // does not matter: a wave (Kill), a defence or a turn-in counting means the event was being played, not waited out.
    // A SubQuest objective is its stage's: the stage's own objectives decide.
    std::optional<double> end;
    for (const auto& q : run.quest_run->quests()) {
        if (!q.active()) continue;
        for (const auto& s : q.objectives) {
            if (!s.counting()) continue;
            const auto* o = catalog_->objective(s.id);
            if (!o) return std::nullopt;
            if (o->type == WorldObjectiveType::SubQuest) continue;
            if (o->type != WorldObjectiveType::ContainerReward && o->type != WorldObjectiveType::Custom)
                return std::nullopt;
            if (const auto at = run.quest_run->ends_at(s)) end = std::max(end.value_or(*at), *at);
        }
    }
    return end;
}

void EventRuntime::save_state() {
    dirty_ = false;
    // Off, the server never reads the file (dynamic_events_start): written from this empty runtime it would lose what
    // it holds (integration review F2).
    if (!state_file_ || !config_.enabled) return;
    EventState state;
    state.world_variables = world_variables_;
    state.not_before = not_before_;
    state.zone_not_before = zone_not_before_;
    state.next_run = next_run_;
    state.schedule = schedule_state();
    if (scheduler_) scheduler_->saved();
    const double offset = wall_offset();
    for (const auto& [id, run] : runs_) {
        if (run->resumable) {
            state.controllers.push_back({id, run->event->name, run->slot_key, run->quest_run->save(offset)});
            continue;
        }
        // Harbinger H0 review (issue 2): the Master is resumed whole -- closed, the realm day's one Harbinger went with
        // it (HarbingerLockout stays 1). Its book as it is now: a slot that waited to stand stands too.
        if (harbinger::is_master(*run->event)) {
            EventStateResumed row;
            row.run = id;
            row.event = run->event->name;
            row.slot = run->slot_key;
            row.state = run->quest_run->save(offset);
            row.book = book_.save(id, offset);
            row.actors = harbinger::save(run->actors, offset);  // H3a
            if (const auto zone = area_variables_.find(run->level_zone); zone != area_variables_.end())
                for (const auto& name : run->area_set)
                    if (const auto v = zone->second.find(name); v != zone->second.end())
                        row.area_variables[name] = v->second;
            state.resumed_runs.push_back(std::move(row));
            continue;
        }
        EventStateRun row;
        row.run = id;
        row.quest = run->quest->id;
        row.event = run->event->name;
        row.stage = stage_text(*run);
        row.started_wall = run->started_at + offset;
        if (const auto end = cooldown_end(*run)) row.cooldown_until_wall = *end + offset;
        row.level_zone = run->level_zone;
        state.open_runs.push_back(std::move(row));
    }
    try {
        state_file_->write(state);
        write_failure_said_ = false;
    } catch (const std::exception& e) {
        if (!write_failure_said_) say(nullptr, std::string("the state file could not be written: ") + e.what());
        write_failure_said_ = true;
    }
}

void EventRuntime::load_state() {
    if (!state_file_) return;
    std::string error;
    const auto state = state_file_->read(&error);
    if (!error.empty()) {
        // Kept, not written over: a lockout in it can be read back by hand (review F4).
        std::string why;
        if (const auto kept = state_file_->set_aside(&why)) {
            say(nullptr, "the state file does not read; starting clean: " + error + "; it is kept as " + kept->string());
        } else {
            say(nullptr, "the state file does not read, and cannot be kept aside (" + why + "); starting clean, and "
                         "it is not written this run so nothing is lost: " + error);
            state_file_.reset();
        }
    }
    for (const auto& [name, value] : state.world_variables) world_variables_[name] = value;
    for (const auto& [quest, wall] : state.not_before) not_before_[quest] = std::max(not_before_[quest], wall);
    for (const auto& [key, wall] : state.zone_not_before)
        zone_not_before_[key] = std::max(zone_not_before_[key], wall);
    next_run_ = std::max(next_run_, state.next_run);
    if (state.schedule.is_object()) {
        // The pauses, and the slots' draws and next fires (the scheduler takes them at its first tick). A GM's mode
        // lasts until a restart: the operator file's stands, and a mode an earlier build kept here is not taken.
        const auto& kept = state.schedule;
        if (const auto mode = kept.value("mode", std::string{}); !mode.empty() && mode != schedule_)
            say(nullptr, fmt::format("the state file holds schedule {} from before the restart: not taken, the operator "
                                     "file's schedule {} stands (a GM's change lasts until a restart)",
                                     mode, schedule_));
        schedule_paused_ = kept.value("paused", false);
        for (const auto& name : kept.value("paused_events", nlohmann::json::array()))
            if (name.is_string()) paused_events_.insert(name.get<std::string>());
        kept_schedule_ = kept.value("slots", nlohmann::json::object());
        if (!kept_schedule_.empty()) kept_schedule_ = nlohmann::json{{"slots", kept_schedule_}};
    }
    const auto close_restarted = [this](const EventStateRun& r) {
        say(nullptr, fmt::format("{} run {} ({}) closed by restart: its creatures went with the process; nothing of it "
                                 "stands",
                                 r.event, r.run, r.stage));
        // M4c review issue 1: it has ended, so the world variables are left as its end leaves them -- what its root's
        // on_failure list sets (WorldQuestRun::ended_world_values). Firebrand's on_start had set
        // Event_Firebrand_Active 1, read back from this file, and nothing set it back: the dragon never came again.
        for (const auto& [name, value] : WorldQuestRun::ended_world_values(*catalog_, r.quest)) {
            auto it = world_variables_.find(name);
            if (it == world_variables_.end()) it = world_variables_.emplace(name, 0).first;
            say(nullptr, fmt::format("{} run {}: world variable {} = {} (was {}), as its on_failure sets it: a run a "
                                     "restart closed has ended",
                                     r.event, r.run, it->first, value, it->second));
            it->second = value;
        }
        const auto* event = catalog_->event(r.event);
        if (r.cooldown_until_wall && event && harbinger::is_master(*event)) {
            // Harbinger H0 review (issue 2): the Master's timer-only steps (P1's 300 s countdown, P2's 120 s, Victory's
            // 60 s) count down to its next phase; they are no cooldown (D8b), and holding a GM's start back by them
            // would only add to the lockout. Such a row: a state file an earlier build wrote.
            say(nullptr, fmt::format("{} run {}: its countdown ({:.0f} s more) is no cooldown: nothing but the lockout "
                                     "holds its next start back",
                                     r.event, r.run, *r.cooldown_until_wall - sink_.wall_seconds()));
        } else if (r.cooldown_until_wall) {
            // M4c review issue 2: an event that runs once per level zone (Lawless PvP: its Spinup and Combat are timed
            // Custom stages, so a run closed in either leaves a cooldown) is held back in the closed run's level zone
            // alone; the others go on as they would have.
            if (event && zoned(*event) && r.level_zone) {
                auto& nb = zone_not_before_[{r.quest, r.level_zone}];
                nb = std::max(nb, *r.cooldown_until_wall);
                const auto* lz = catalog_->location(r.level_zone);
                say(nullptr, fmt::format("{} may not start again in level zone {} before {:.0f} s from now (its "
                                         "cooldown stage); its other level zones are not held",
                                         r.event, lz ? lz->name : id_text(r.level_zone),
                                         *r.cooldown_until_wall - sink_.wall_seconds()));
            } else {
                auto& nb = not_before_[r.quest];
                nb = std::max(nb, *r.cooldown_until_wall);
                say(nullptr, fmt::format("{} may not start again before {:.0f} s from now (its cooldown stage)",
                                         r.event, *r.cooldown_until_wall - sink_.wall_seconds()));
            }
        }
        next_run_ = std::max(next_run_, r.run + 1);
    };
    for (const auto& r : state.open_runs) close_restarted(r);
    const double offset = wall_offset();
    for (const auto& c : state.controllers) {
        next_run_ = std::max(next_run_, c.run + 1);
        const auto* event = catalog_->event(c.event);
        if (!event || runs_.count(c.run)) {
            say(nullptr, fmt::format("controller {} run {} not resumed: {}", c.event, c.run,
                                     event ? "its id is taken" : "no such event"));
            continue;
        }
        auto made = std::make_unique<EventRun>();
        auto& run = *made;
        run.id = c.run;
        run.event = event;
        run.quest = catalog_->quest(event->quest);
        run.slot_key = c.slot.empty() && !event->slots.empty() ? event->slots.front() : c.slot;
        run.slot = catalog_->slot(run.slot_key);
        run.location = run.slot ? catalog_->location(run.slot->location) : nullptr;
        if (run.location) run.centre = run.location->map_location.value_or(run.location->origin.value_or(Vec3{}));
        run.radius_cm = run.slot && run.slot->marker_radius_cm > 0 ? run.slot->marker_radius_cm : 20000;
        run.wire_location = run.slot ? (run.slot->wire_location ? run.slot->wire_location : run.slot->location) : 0;
        run.level_zone = run.slot ? run.slot->area_level_zone : 0;
        run.place = place_of(*event, run.slot);
        run.hidden = true;
        run.resumable = true;
        try {
            run.quest_run = std::make_unique<WorldQuestRun>(
                WorldQuestRun::restore(*catalog_, c.state, offset,
                                       context_for(c.run, event->name, run.slot ? run.slot->area_level_zone : 0)));
        } catch (const std::exception& e) {
            say(nullptr, fmt::format("controller {} run {} not resumed: {}", c.event, c.run, e.what()));
            continue;
        }
        run.started_at = run.quest_run->root().started_at;
        runs_.emplace(c.run, std::move(made));
        membership_.open(c.run, EventArea::everyone());
        book_.open(c.run, nullptr);
        say(&run, fmt::format("resumed after a restart ({}), fast-forwarded to now", stage_text(run)));
        sink_.run_opened(run);
        WorldQuestEffects fx;
        run.quest_run->advance(now(), fx);
        apply(c.run, fx);
    }
    // Harbinger H0 review (issue 2): the Master, resumed whole; one that cannot be is closed as an open run is.
    for (const auto& r : state.resumed_runs)
        if (const auto closing = resume(r)) close_restarted(*closing);
    // A state file of an earlier build may hold slots that waited for the run before them ("waiting"): there is no such
    // wait any more (a slot that fires while its place's run lives is skipped), so they are dropped.
    dirty_ = true;
    save_state();
}

std::optional<EventStateRun> EventRuntime::resume(const EventStateResumed& saved) {
    next_run_ = std::max(next_run_, saved.run + 1);
    const auto* event = catalog_->event(saved.event);
    EventStateRun closing;
    closing.run = saved.run;
    closing.event = saved.event;
    closing.quest = event ? event->quest : 0;
    closing.stage = "not resumed";
    const auto refuse = [&](const std::string& why) -> std::optional<EventStateRun> {
        say(nullptr, fmt::format("{} run {} not resumed after the restart: {}", saved.event, saved.run, why));
        return closing;
    };
    if (!event) return refuse("no such event");
    if (!harbinger::is_master(*event)) return refuse("only the Harbinger's Master is resumed whole");
    if (runs_.count(saved.run)) return refuse("its id is taken");
    const auto* quest = catalog_->quest(event->quest);
    const auto* slot = catalog_->slot(saved.slot);
    const auto* location = slot ? catalog_->location(slot->location) : nullptr;
    if (!quest || !slot || !location) return refuse("its quest, its slot or its place is not in the catalog");
    closing.level_zone = slot->area_level_zone;
    std::string error;
    auto sets = sets_.get(event->name, &error);
    if (!sets) return refuse(error);
    const double offset = wall_offset();
    std::unique_ptr<WorldQuestRun> quest_run;
    try {
        quest_run = std::make_unique<WorldQuestRun>(WorldQuestRun::restore(
            *catalog_, saved.state, offset, context_for(saved.run, event->name, slot->area_level_zone)));
    } catch (const std::exception& e) {
        return refuse(e.what());
    }
    auto made = std::make_unique<EventRun>();
    auto& run = *made;
    run.id = saved.run;
    run.event = event;
    run.quest = quest;
    run.slot = slot;
    run.slot_key = slot->key;
    run.location = location;
    run.level_zone = slot->area_level_zone;
    run.centre = location->map_location.value_or(location->origin.value_or(Vec3{}));
    run.radius_cm = slot->marker_radius_cm > 0 ? slot->marker_radius_cm : 20000;
    run.wire_location = slot->wire_location ? slot->wire_location : slot->location;
    run.hidden = event->hidden || quest->title.empty();
    run.sets = sets;
    run.held = held_trackers(*event, sets.get());
    run.quest_run = std::move(quest_run);
    run.started_at = run.quest_run->root().started_at;
    run.defend_checked_at = now();
    // H3a: its actor state as saved (a row an earlier build wrote has none: the defaults), before the timers the downtime
    // passed run their functions on it. A key of the wrong type takes its default and is named below (never a throw:
    // nothing here would catch one, and load_state's caller would drop the whole runtime).
    std::vector<std::string> actors_unread;
    run.actors = harbinger::restore(saved.actors, offset, &actors_unread);
    const auto id = run.id;
    runs_.emplace(id, std::move(made));
    membership_.open(id, run.hidden ? EventArea::everyone() : EventArea::of(location, run.centre, run.radius_cm));
    book_.open(id, sets);
    std::string why;
    size_t standing = 0;
    try {
        standing = book_.restore(id, saved.book, offset, now(), &why);
    } catch (const std::exception& e) {
        why = e.what();
    }
    for (const auto& [name, value] : saved.area_variables) {
        area_variables_[run.level_zone][name] = value;
        run.area_set.insert(name);
    }
    const auto* region = harbinger::region_of_location(slot->location);
    say(&run, fmt::format("resumed after a restart ({}) at {} ({}){}: {} slot(s) of its book to stand again, as the "
                          "last write held them{}; its timers fast-forwarded to now (the time the server was down "
                          "counts, as a controller's, D8a); {} AreaMapVariable(s) set again",
                          stage_text(run), location->display.empty() ? location->name : location->display, slot->key,
                          region ? fmt::format(", region {} ({})", region->name, region->code) : std::string(),
                          standing, why.empty() ? std::string() : " (" + why + ")", saved.area_variables.size()));
    say(&run, harbinger_core_line(*quest));
    if (saved.actors.is_null()) say_once(run, fmt::format("{} (it is in {} now)", harbinger::kActorsResumeNote,
                                                          stage_text(run)));
    if (!actors_unread.empty()) {
        std::string keys;
        for (const auto& key : actors_unread) keys += (keys.empty() ? "" : ", ") + key;
        say(&run, fmt::format("Approximation: its saved actor state holds keys of the wrong type (a damaged or "
                              "hand-edited row): {} took the class default (Harbinger H3a; state only, nothing sent)",
                              keys));
    }
    if (!harbinger::at_defaults(run.actors))
        say(&run, "its actors as saved (Harbinger H3a; state only, nothing sent): " +
                      harbinger::describe(run.actors, now()));
    for (const auto& [objective, held_why] : run.held) {
        const auto* o = catalog_->objective(objective);
        say(&run, fmt::format("{} {} is held: {}",
                              o && o->type == WorldObjectiveType::Interact ? "Approximation: Interact" : "DefendNPC",
                              o ? o->name : id_text(objective), held_why));
    }
    // Harbinger H1: its Exterior is in the book it saved (or, all day, counted again); one saved with none stands now.
    stand_exterior(run, "resume");
    sink_.run_opened(run);
    WorldQuestEffects fx;
    run.quest_run->advance(now(), fx);
    apply(id, fx);
    dirty_ = true;
    return std::nullopt;
}

// ---- the schedule ------------------------------------------------------------------------------------------------------

const std::vector<std::string>& EventRuntime::scheduled_events() {
    static const std::vector<std::string> kEvents = {
        // M1
        "GoblinGraverobbers", "EVT_GBL_RVR_Firebrand_Lockout", "GBL_EVT_HAR_LockoutReset",
        // M2. ArborOverrun's slot is not watched while its first wave's eggs cannot stand (cannot_be_done).
        "GrumpyGremOutbreak", "Anklebiters", "ArborOverrun",
        // M4a: the kill, timer and stage events (DESIGN.md 4.1). Thrumchurn Wheel (its gearbox) and Unpleasant Hill (its
        // mounds) wait on interactables with no Blueprint: not watched either (cannot_be_done).
        "zLegacy_EVT_JUN_0012_AVW_AViolentWreck", "zLegacy_Event_RVR_M703_AngryHarvest",
        "zLegacy_EVT_TUR_0010_BurningHatred", "zLegacy_ProgE_0006_CarphinBlooms", "zLegacy_EVT_TUR_0006_CrabbyHunt",
        "zLegacy_EVT_TUR_0009_HotSandsBoogie", "RVR_FTUE_EVENT_UpperAelanRuins_Goblins",
        "zLegacy_EVT_TUR_0001_IguanaSteaks", "zLegacy_EVT_SAN_0011_LambastedSandblasted",
        "zLegacy_EVT_TUR_0002_MisplacedFaith", "zLegacy_EVT_SAN_0001_ScorpionCharmer",
        "zLegacy_RVR_Event_0010_SpiderPass2", "zLegacy_EVT_JUN_0015_EKK_EyeofKulKuu",
        "zLegacy_EVT_SAN_0016_TFF_TheFinalFlame", "zLegacy_EVT_ANV_0005_NexusRegulator",
        "zLegacy_EVT_JUN_0007_TheUnderbloom", "zLegacy_EVT_ANV_0006_ThrumchurnWheel",
        "zLegacy_EVT_JUN_0005_Unfortunate_Souls", "zLegacy_EVT_JUN_0002_Millefiori",
        // M4b: the DefendNPC, turn-in and participants events (DESIGN.md 4.1). Three are not watched (cannot_be_done):
        // Ambush, Caravan Down! (its 15 supplies are a turn-in), Pilgrim's Piety (only its shrine's use raises
        // PilgrimRitual) and Rosefall (an interactable with no Blueprint moves it, a GameEventTrigger response).
        // Oakenbear runs since #1440 (its bear's Blueprint is exported).
        "zLegacy_SAN_Prismarium_BossWaveEvent", "zLegacy_TUR_PyrespireVent_BossWaveEvent",
        "zLegacy_ANV_Starter_Area_HammerRest_Event_ClayChamber", "zLegacy_EVT_SAN_0008_AeternasClimb",
        "zLegacy_EVT_SAN_0006_NajashDesertAmbush_Simple", "zLegacy_EVT_SAN_0002_SimpleAmbush_Event", "AmbushCaravanDown",
        "zLegacy_Event_RVR_M1101_T1KaBloom", "zLegacy_EVT_JUN_0010_Beetlebomb", "zLegacy_EVT_JUN_0014_RaptorBush",
        "zLegacy_EVT_SAN_0009_Gatorator", "zLegacy_EVT_TUR_0008x_StoneGroove", "zLegacy_RVR_Samias_FrontYard_Gremulator",
        "zLegacy_EVT_RVR_PopUp_NewMushroomRiver", "zLegacy_ED_Oakenbane1_Bear", "zLegacy_ED_0015_PilgrimsProblem_Event",
        "zLegacy_ProgE_RVR_0002_TitansRing_RisenRanks", "zLegacy_0030_CSB_Rosefall_Lady_of_the_Rose_Event",
        "zLegacy_EVT_RVR_0001_AbandonedAmbush", "zLegacy_EVT_TUR_0003_BigScrap",
        "zLegacy_ED_RVR_Roadside_BanditAttackOnConvoy", "zLegacy_EVT_JUN_0008_Mycophilia",
        "zLegacy_Gravepeak_The_Unkindness_of_Ravens", "zLegacy_RVR_HWH_Kingfish_Event_01",
        // M4c: effects, alignments and world variables. Lawless PvP runs once per level zone (D2); Firebrand waits on
        // its lockout (the M1 controller above). Skla'Risha has no calendar slot: a GM starts her at her place.
        "NCS_Lawless_PvP_Event", "zLegacy_WorldBoss_Firebrand_Red_Dragon", "zLegacy_ED_RVR_M902_InnocentFavor",
        // #987: Lords of Oakenbane (t365 zLegacy_ED_Oakenbane3_LordsOfOak + t112 ED_Oakenbane3_LordsOfOak at The Great Oak).
        "zLegacy_ED_Oakenbane3_LordsOfOak",
    };
    return kEvents;
}

void EventRuntime::ensure_scheduler() {
    if (scheduler_ || !config_.enabled) return;
    scheduler_.emplace(options_.seed, [this](double wall) { return sink_.realm_utc_offset(wall); });
    const auto& supported = scheduled_events();
    std::vector<std::string> watched, waiting;
    std::vector<const WorldEvent*> runs_whole;
    for (const auto& e : catalog_->events()) {
        const auto mode = config_.mode(e.name);
        if (mode != "retail" && mode != "housekeeping") continue;
        const bool listed = std::any_of(supported.begin(), supported.end(),
                                        [&](const std::string& s) { return same_name(s, e.name); });
        if (!listed || !catalog_->unsupported_types(e).empty()) {
            waiting.push_back(mode == "retail" ? e.name : e.name + " (housekeeping)");
            continue;
        }
        runs_whole.push_back(&e);
    }
    // Their sets in one read of world-event-sets.json, here at the first tick: a scheduled start then reads nothing on
    // the game loop, where each event's first read took ~80 ms (integration review F4).
    std::vector<std::string> standing;
    for (const auto* e : runs_whole)
        if (catalog_->stands_creatures(*e)) standing.push_back(e->name);
    std::string sets_error;
    sets_.preload(standing, &sets_error);
    if (!sets_error.empty()) say(nullptr, "the scheduled events' sets do not read: " + sets_error);
    size_t slots = 0;
    for (const auto* event : runs_whole) {
        const auto& e = *event;
        const auto mode = config_.mode(e.name);
        // One that can never be done here is not watched: it would only fail on its timer at every slot (Arbor
        // Overrun's eggs: 36 failed runs a day; M2 runtime and integration reviews F1).
        if (const auto sets = catalog_->stands_creatures(e) ? sets_.get(e.name) : nullptr)
            if (const auto why = cannot_be_done(e, *sets)) {
                say(nullptr, fmt::format("the schedule does not start {}: {}. A GM may start it with !worldevent start "
                                         "{} force",
                                         e.name, *why, e.name));
                continue;
            }
        size_t added = 0;
        for (const auto& key : e.slots) {
            const auto* slot = catalog_->slot(key);
            if (!slot) continue;
            if (slot->closed()) {
                say(nullptr, fmt::format("{} slot {} is not watched: it is closed -- its EndTime is not after its "
                                         "StartTime and bNoEndTime is false, so read literally it never opens "
                                         "(INFERRED); a GM may start it with !worldevent start {}",
                                         e.name, key, e.name));
                continue;
            }
            std::string why;
            if (scheduler_->add(*slot, e.name, &why)) ++added;
            else say(nullptr, fmt::format("{} slot {} is not watched: {}", e.name, key, why));
        }
        if (added) {
            watched.push_back(fmt::format("{} ({})", e.name, mode));
            slots += added;
        }
    }
    scheduler_->restore(kept_schedule_, sink_.wall_seconds());
    kept_schedule_ = nullptr;
    const auto joined = [](const std::vector<std::string>& names) {
        std::string out;
        for (const auto& n : names) out += (out.empty() ? "" : ", ") + n;
        return out.empty() ? std::string("none") : out;
    };
    say(nullptr, fmt::format("the schedule is {}{}: {} slot(s) of {} event(s) watched: {}", schedule_,
                             schedule_paused_ ? " and paused" : "", slots, watched.size(), joined(watched)));
    // One line, once: what the schedule leaves to a later milestone.
    if (!waiting.empty())
        say(nullptr, fmt::format("the schedule does not start {} event(s) the runtime does not run whole yet: {}",
                                 waiting.size(), joined(waiting)));
    dirty_ = true;
}

void EventRuntime::run_schedule() {
    if (!config_.enabled) return;
    ensure_scheduler();
    const double wall = sink_.wall_seconds();
    for (const auto& fire : scheduler_->due(wall))
        if (const auto* event = catalog_->event(fire.event)) scheduled_start(*event, fire, "the schedule");
}

void EventRuntime::scheduled_start(const WorldEvent& event, const EventScheduler::Fire& fire, const std::string& by) {
    const auto mode = config_.mode(event.name);
    if (mode == "retail") {
        if (schedule_ != "retail" || schedule_paused_ || paused_events_.count(event.name)) return;
    } else if (mode != "housekeeping") {
        return;
    }
    // A slot that fires while a run of the event holds its place is skipped (refused as running, said once), even when
    // that run ends a moment later: retail's Arbor Overrun (cron 0 5/10, wave timer 2400 s) expired at 17:05:01.9, 1.9 s
    // after its 17:05:00 slot, and no run followed it in the capture (reference trace, 17:04:57.7 to
    // 17:05:04.3; Event_Toast_Expired pkt329). Until 2026-11-23 such a slot waited for the run and started as it closed
    // (back to back, M2 trial C-1: our own trial, not retail's).
    StartOptions options;
    for (size_t i = 0; i < event.slots.size(); ++i)
        if (event.slots[i] == fire.slot) options.place = static_cast<int>(i) + 1;
    options.by = by;
    options.scheduled = true;
    const auto result = start(event.name, options);
    auto& last = schedule_refusal_[place_key(event, fire.slot)];  // per place: each place's runs are its own (D2)
    if (result.ok) {
        last.clear();
        return;
    }
    // The same reason with other numbers (the seconds a cooldown has left) is not said again.
    const auto reason = reason_of(result.message);
    if (reason != last)
        say(nullptr, result.message + " (the schedule's fire at " + civil_text(scheduler_->civil_of(fire.slot, fire.wall)) +
                         "; said again when the reason changes)");
    last = reason;
}

nlohmann::json EventRuntime::schedule_state() const {
    nlohmann::json out = nlohmann::json::object();
    out["paused"] = schedule_paused_;
    out["paused_events"] = std::vector<std::string>(paused_events_.begin(), paused_events_.end());
    if (scheduler_) out["slots"] = scheduler_->save().value("slots", nlohmann::json::object());
    else if (kept_schedule_.is_object()) out["slots"] = kept_schedule_.value("slots", nlohmann::json::object());
    return out;
}

EventRuntime::Result EventRuntime::set_schedule(std::string_view mode, std::string_view by) {
    Result result;
    if (!config_.enabled) {
        result.message = kRuntimeOff;
        return result;
    }
    if (mode != "retail" && mode != "manual" && mode != "off") {
        result.message = "The schedule is retail, manual or off.";
        return result;
    }
    const auto before = schedule_;
    schedule_ = std::string(mode);
    say(nullptr, fmt::format("schedule {} (was {}){}, until the server restarts", schedule_, before, by_text(by)));
    result.ok = true;
    result.message = fmt::format(
        "The schedule is {} now (was {}).{}{}", schedule_, before,
        schedule_ == config_.schedule
            ? std::string(" That is what config/world-events.json says.")
            : fmt::format(" It lasts until the server restarts: config/world-events.json says {}; edit its \"schedule\" "
                          "to keep {}.",
                          config_.schedule, schedule_),
        schedule_ == "retail" && schedule_paused_ ? " The schedule is paused: !worldevent unpause starts events again."
                                                 : "");
    return result;
}

EventRuntime::Result EventRuntime::pause(std::string_view name, std::string_view by) {
    Result result;
    if (!config_.enabled) {
        result.message = kRuntimeOff;
        return result;
    }
    if (name.empty()) {
        schedule_paused_ = true;
        result.message = "The schedule is paused: no retail event starts by it (housekeeping goes on). The pause is kept "
                         "over a restart until !worldevent unpause.";
    } else {
        const auto* event = resolve(name, result);
        if (!event) return result;
        if (config_.mode(event->name) == "housekeeping") {
            // D22: a lockout only its controller clears would stay set for good (integration review F3: the pause
            // was answered and kept, and the controller started anyway).
            result.message = fmt::format("{} is a housekeeping controller: it starts on its own cron whenever the runtime "
                                         "is on, whatever the schedule and its pauses, so it is not paused.",
                                         event->name);
            say(nullptr, fmt::format("pause {} refused: a housekeeping controller{}", event->name, by_text(by)));
            return result;
        }
        paused_events_.insert(event->name);
        result.message = fmt::format("{} is paused: the schedule does not start it. The pause is kept over a restart "
                                     "until !worldevent unpause {}.",
                                     event->name, event->name);
    }
    say(nullptr, fmt::format("pause {}{}", name.empty() ? "the schedule" : std::string(name), by_text(by)));
    dirty_ = true;
    save_state();
    result.ok = true;
    return result;
}

EventRuntime::Result EventRuntime::unpause(std::string_view name, std::string_view by) {
    Result result;
    if (!config_.enabled) {
        result.message = kRuntimeOff;
        return result;
    }
    if (name.empty()) {
        schedule_paused_ = false;
        result.message = "The schedule runs again.";
    } else {
        const auto* event = resolve(name, result);
        if (!event) return result;
        paused_events_.erase(event->name);
        result.message = fmt::format("{} is not paused.", event->name);
    }
    say(nullptr, fmt::format("unpause {}{}", name.empty() ? "the schedule" : std::string(name), by_text(by)));
    dirty_ = true;
    save_state();
    result.ok = true;
    return result;
}

bool EventRuntime::paused(std::string_view name) const {
    if (name.empty()) return schedule_paused_;
    return paused_events_.count(name) != 0;
}

std::vector<std::string> EventRuntime::schedule_lines(std::string_view name) const {
    std::vector<std::string> out;
    out.push_back(fmt::format("The schedule is {}{}{}.", schedule_, schedule_paused_ ? ", paused" : "",
                              schedule_ == config_.schedule
                                  ? std::string()
                                  : fmt::format(" (a GM's, until the server restarts: config/world-events.json says {})",
                                                config_.schedule)));
    if (!scheduler_) {
        out.push_back(config_.enabled ? "It starts watching at the first tick." : "The runtime is off.");
        return out;
    }
    const double wall = sink_.wall_seconds();
    const WorldEvent* only = nullptr;
    if (!name.empty()) {
        Result result;
        only = resolve(name, result);
        if (!only) return {result.message};
    }
    for (const auto& e : scheduler_->entries()) {
        if (only && !same_name(only->name, e.event)) continue;
        const auto mode = config_.mode(e.event);
        std::string next = "no next fire";
        if (e.next_wall)
            next = fmt::format("next {} {} (in {:.0f} s)", civil_text(scheduler_->civil_of(e.slot, *e.next_wall)),
                               e.realm ? "realm time" : "UTC", *e.next_wall - wall);
        std::string held;
        if (mode == "retail" && schedule_ != "retail") held = ", held: the schedule is " + schedule_;
        else if (mode == "retail" && (schedule_paused_ || paused_events_.count(e.event))) held = ", held: paused";
        out.push_back(fmt::format("{} ({}) slot {}: \"{}\", {}{}", e.event, mode, e.slot, e.cron.text(), next, held));
    }
    return out;
}

}  // namespace aoc::dynamic_events
