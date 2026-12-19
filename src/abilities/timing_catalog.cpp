// Holds the bodies moved out of timing_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/timing_catalog.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

std::optional<AbilityEvent> AbilityTiming::next_loop_hit(std::string_view section, int key,
                                                       double elapsed, double rate) const {
    if (!(rate > 0) || !std::isfinite(rate) || !std::isfinite(elapsed)) return std::nullopt;
    const auto name = std::find(section_names.begin(), section_names.end(), section);
    if (name == section_names.end()) return std::nullopt;
    const auto index = static_cast<size_t>(name - section_names.begin());
    if (index + 1 >= sections.size() || !(sections[index + 1] > sections[index])) return std::nullopt;
    const double period = at_wall(sections[index + 1], rate, 0) - at_wall(sections[index], rate, 0);
    if (!(period > 0)) return std::nullopt;
    std::optional<AbilityEvent> next;
    for (const auto& hit : hits) {
        if (hit.key != key || hit.at < sections[index] || hit.at >= sections[index + 1]) continue;
        double due = at_wall(hit.at, rate, 0);
        if (due <= elapsed) due += (std::floor((elapsed - due) / period) + 1) * period;
        if (!std::isfinite(due)) continue;
        if (!next || due < next->at) {
            next = hit;
            next->montage = hit.at;
            next->at = static_cast<float>(due);
        }
    }
    return next;
}

float AbilityTiming::into_section(float montage_time) const {
    float start = 0;
    for (const auto at : sections)
        if (at <= montage_time) start = at; else break;
    return montage_time - start;
}

std::vector<int> AbilityTiming::effect_keys() const {
    std::vector<int> out;
    for (const auto& step : steps)
        for (const auto& event : step.effects) out.push_back(event.key);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

AbilityTiming AbilityTiming::for_step(int index) const {
    if (index <= 0 || static_cast<size_t>(index) >= steps.size()) return *this;
    const auto& step = steps[static_cast<size_t>(index)];
    AbilityTiming out = *this;
    out.cast_end = step.cast_end;
    out.anim_end = step.anim_end;
    out.sections = step.sections;
    out.section_names = step.section_names;
    out.fires = step.fires;
    out.hits = step.hits;
    out.spawns = step.spawns;
    out.windows = step.windows;
    out.locks = step.locks;
    out.lunges = step.lunges;
    out.effects = step.effects;
    out.root_motion_montage = step.root_motion_montage;
    out.target_snapshot_at = step.target_snapshot_at;
    if (!step.montage.empty()) out.montage = step.montage;
    return out;
}

float AbilityTiming::locked_before(float until) const {
    float locked = 0;
    for (const auto& lock : locks)
        locked += std::max(0.0f, std::min(lock.end, until) - std::min(lock.at, until));
    return locked;
}

double AbilityTiming::play_rate(double speed) const {
    if (!(speed > 0) || !(anim_end > 0)) return speed;
    const double locked = locked_before(anim_end);
    const double unlocked = anim_end - locked;
    if (!(unlocked > 0)) return speed;
    const double wanted = anim_end / speed - locked;
    return wanted > 0 ? unlocked / wanted : speed;
}

double AbilityTiming::wall_from(double from, double to, double rate) const {
    if (to <= from) return 0.0;
    const auto stretched = [rate](double seconds) { return rate > 0 ? seconds / rate : seconds; };
    double wall = 0.0, position = from;
    for (const auto& lock : locks) {
        if (lock.at < from || lock.at >= to) continue;
        const double begin = std::max<double>(lock.at, position);
        const double end = std::min<double>(lock.end, to);
        if (end <= begin) continue;
        wall += stretched(begin - position) + (end - begin);
        position = end;
    }
    return wall + stretched(to - position);
}

size_t AbilityTiming::shots() const {
    if (!fires.empty()) return fires.size();
    if (!hits.empty()) return hits.size();
    return 0;
}

std::vector<double> AbilityTiming::impacts(double distance_cm) const {
    std::vector<double> out;
    for (const auto& landing : arrivals(distance_cm)) out.push_back(landing.at);
    return out;
}

double AbilityTiming::at_wall(double montage_seconds, double rate, double resume) const {
    const bool jumps = resume > cast_end && cast_end > 0 && montage_seconds >= resume;
    if (!jumps) return wall_from(0.0, montage_seconds, rate);
    return wall_from(0.0, cast_end, rate) + wall_from(resume, montage_seconds, rate);
}

bool AbilityTiming::ends_at_length(int32_t animation) const {
    const bool is_base_step = animation <= 0 || static_cast<size_t>(animation) >= steps.size();
    return is_base_step && length > 0;
}

std::vector<int> AbilityTiming::launches() const {
    std::vector<int> out(fires.size(), 0);
    // What the montage has put up, oldest first. A spawn whose key was
    // never read is not one of them: nothing is selected by a zero.
    std::vector<const AbilityEvent*> standing;
    for (const auto& spawn : spawns)
        if (spawn.key) standing.push_back(&spawn);
    std::stable_sort(standing.begin(), standing.end(),
                     [](const AbilityEvent* a, const AbilityEvent* b) { return a->at < b->at; });
    std::vector<bool> gone(standing.size(), false);
    // In the order the launches happen, which is not the order they are
    // written in for every export.
    std::vector<size_t> order(fires.size());
    for (size_t index = 0; index < order.size(); ++index) order[index] = index;
    std::stable_sort(order.begin(), order.end(),
                     [this](size_t a, size_t b) { return fires[a].at < fires[b].at; });
    for (const size_t index : order) {
        const auto& fire = fires[index];
        out[index] = fire.key;
        if (!fire.existing) continue;
        std::vector<size_t> up;
        for (size_t which = 0; which < standing.size(); ++which)
            if (!gone[which] && standing[which]->at <= fire.at + 1e-4f) up.push_back(which);
        if (up.empty()) continue;
        size_t pick = fire.newest ? up.back() : up.front();
        // The one it names, where it names one that is standing. A key
        // that named nothing standing is not a reason to launch nothing:
        // the oldest goes, which is what a single spawn always meant.
        if (fire.key)
            for (const size_t which : up)
                if (standing[which]->key == fire.key) {
                    pick = which;
                    if (!fire.newest) break;
                }
        gone[pick] = true;
        out[index] = standing[pick]->key;
    }
    return out;
}

std::vector<AbilityEvent> AbilityTiming::arrivals(double distance_cm, double rate,
                                                 double resume,
                                                 const std::function<bool(int)>& excludes_enemy,
                                                 const std::function<bool(int)>& deals_damage,
                                                 const std::function<bool(int)>& lands_beside_launches) const {
    std::vector<AbilityEvent> out;
    const auto wall = [this, rate, resume](double montage_seconds) {
        return at_wall(montage_seconds, rate, resume);
    };
    const auto lands_on_enemy = [&excludes_enemy](const std::vector<AbilityEvent>& fired) {
        if (!excludes_enemy) return true;
        for (const auto& hit : fired) {
            if (!excludes_enemy(hit.key)) return true;
            for (const int also : hit.also)
                if (!excludes_enemy(also)) return true;
        }
        return false;
    };
    // A window with `bEnableMultipleHits` strikes again every
    // `HitIntervalInSeconds` for as long as it lasts -- measured out of
    // `CM_M_ABLT_Blizzard_Montage`, whose window ticks every 0.5 s over
    // 6.63. The cap is there so a malformed interval cannot produce an
    // unbounded queue rather than because any record needs more.
    const auto expand_window = [&wall, &out](const AbilityWindow& window) {
        const double step = window.multiple_hits && window.interval > 0
            ? window.interval : 0.0;
        for (int tick = 0; tick < kWindowTicksMax; ++tick) {
            const double moment = window.at + step * tick;
            out.push_back({static_cast<float>(wall(moment)), window.key,
                           static_cast<float>(moment)});
            if (step <= 0.0 || step * (tick + 1) >= window.duration) break;
        }
    };
    if (!fires.empty()) {
        const auto thrown = launches();
        for (size_t index = 0; index < fires.size(); ++index) {
            const auto& fire = fires[index];
            const auto projectile = thrown[index];
            const auto speed = speed_of(projectile);
            AbilityEvent landing{static_cast<float>(wall(fire.at)
                                                    + (speed > 0 ? distance_cm / speed : 0.0)),
                                 0, fire.at};
            landing.projectile = projectile;
            // Whether it throws a projectile put up earlier rather than one
            // of its own, so a caller can tell two arrows from one arrow
            // the montage both spawned and fired (`strike_volume`'s
            // gathering volley).
            landing.existing = fire.existing;
            out.push_back(landing);
        }
        // And the point hits the caller asks for beside them, each at its
        // own notify time under its own key, with the notify's other keys,
        // the same landing the branch below makes of one (`Tank_Grapple`'s
        // key 3, `lands_beside_launches`).
        if (lands_beside_launches)
            for (const auto& hit : hits) {
                if (!lands_beside_launches(hit.key)) continue;
                AbilityEvent landing{static_cast<float>(wall(hit.at)), hit.key, hit.at};
                landing.also = hit.also;
                out.push_back(std::move(landing));
            }
    } else if (!hits.empty() && (windows.empty() || lands_on_enemy(hits))) {
        // With the notify's other keys, which land beside its own
        // (abilities/notify_hits.h). Read even when every one of them
        // excludes the enemy (`key_excludes_enemy`) so long as the
        // montage opens no window to read instead:
        // `Tank_TremoringBellow`'s own notify time is what times its
        // recursion (`self_recursions`), and an empty list here is what
        // both `strike_volume` and `strike_active_target` read as "no
        // animation timing", landing key 0 at once in its place.
        for (const auto& hit : hits) {
            AbilityEvent landing{static_cast<float>(wall(hit.at)), hit.key, hit.at};
            landing.also = hit.also;
            out.push_back(std::move(landing));
        }
        // The window beside them, not instead of them: `Mage_Blizzard`'s
        // key-1 window is `Shard_Damage`'s fourteen ticks, a different
        // record from the key-2 `Chilled_Hit` blows just added. No real
        // ability's point hits deal damage under a key `hits` already
        // carries here (`docs/open-defects.md`, this fix's review round),
        // but the guard is kept all the same (playtest 1214553d): a window
        // whose key is already struck at a moment is that same hit written
        // twice, so it is left to the impact rather than landed again on the
        // window's clock.
        if (deals_damage)
            for (const auto& window : windows) {
                if (std::any_of(hits.begin(), hits.end(),
                                [&](const AbilityEvent& hit) { return hit.key == window.key; }))
                    continue;
                if (deals_damage(window.key)) expand_window(window);
            }
    } else {
        // Nothing is launched and nothing is struck at a moment, so the
        // window is what does the damage: `Tank_Slam` opens one for
        // 0.1192 s at 0.4756 and has neither a launch nor an impact, and
        // without this it falls back to landing at once.
        for (const auto& window : windows) expand_window(window);
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.at < b.at; });
    return out;
}

float AbilityTiming::speed_of(int projectile_key) const {
    if (speeds.empty()) return 0;
    const auto it = speeds.find(projectile_key);
    return it != speeds.end() ? it->second : speeds.begin()->second;
}

TimingCatalog TimingCatalog::load(const std::filesystem::path& path) {
    TimingCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    // The lock windows, ascending, from either an ability row or one of
    // its steps. An export written before the containers were read for
    // them carries none, and a montage with none plays at the stat.
    const auto locks_of = [](const nlohmann::json& from) {
        std::vector<LockWindow> out;
        const auto found = from.find("locks");
        if (found != from.end() && found->is_array())
            for (const auto& value : *found) {
                LockWindow lock{value.value("at", 0.0f), value.value("end", 0.0f)};
                if (lock.end > lock.at) out.push_back(lock);
            }
        std::sort(out.begin(), out.end(),
                  [](const auto& a, const auto& b) { return a.at < b.at; });
        return out;
    };
    // The lunge windows, ascending, the same shape `locks_of` reads a lock
    // window in, plus the `FOverrideVelocity` fields a walker in flight asks
    // of one (`LungeWindow`; `design generator`'s own `lunges`
    // key, which carries more than is read here). An export written before the
    // containers were read for them carries none.
    const auto lunges_of = [](const nlohmann::json& from) {
        std::vector<LungeWindow> out;
        const auto found = from.find("lunges");
        if (found != from.end() && found->is_array())
            for (const auto& value : *found) {
                LungeWindow window;
                window.at = value.value("at", 0.0f);
                window.end = value.value("end", 0.0f);
                window.location_type = value.value("location_type", 0);
                window.affected = value.value("affected", 0);
                if (const auto field = value.find("location");
                    field != value.end() && field->is_array() && field->size() == 3
                    && (*field)[0].is_number() && (*field)[1].is_number() && (*field)[2].is_number()) {
                    window.location = {(*field)[0].get<float>(), (*field)[1].get<float>(), (*field)[2].get<float>()};
                }
                window.constant_time = value.value("constant_time", false);
                window.speed = value.value("speed", 0.0f);
                window.force_look_at = value.value("force_look_at", false);
                if (const auto field = value.find("arrived_dist"); field != value.end() && field->is_number())
                    window.arrived_dist = field->get<float>();
                window.looping = value.value("looping", false);
                if (const auto field = value.find("max_time"); field != value.end() && field->is_number())
                    window.max_time = field->get<float>();
                window.loop_complete_section = value.value("loop_complete_section", std::string{});
                if (const auto field = value.find("stop_short_cm"); field != value.end() && field->is_number())
                    window.stop_short_cm = std::max(0.0f, field->get<float>());
                if (const auto field = value.find("root_motion"); field != value.end() && field->is_boolean())
                    window.root_motion = field->get<bool>();
                if (window.end > window.at) out.push_back(window);
            }
        std::sort(out.begin(), out.end(),
                  [](const auto& a, const auto& b) { return a.at < b.at; });
        return out;
    };
    for (const auto& row : document.value("records", nlohmann::json::array())) {
        const auto name = row.value("name", std::string{});
        if (name.empty()) continue;
        AbilityTiming entry;
        // An ability with no cast bar and no animation end writes null
        // rather than leaving the key out, so the type is checked rather
        // than defaulted.
        const auto number = [&row](const char* key) {
            const auto it = row.find(key);
            return it != row.end() && it->is_number() ? it->get<float>() : 0.0f;
        };
        const auto times = [&row](const char* key) {
            std::vector<float> out;
            const auto it = row.find(key);
            if (it != row.end() && it->is_array())
                for (const auto& value : *it)
                    if (value.is_number()) out.push_back(value.get<float>());
            return out;
        };
        entry.montage = row.value("montage", std::string{});
        entry.length = number("length");
        entry.cast_end = number("cast_end");
        entry.anim_end = number("anim_end");
        entry.locks = locks_of(row);
        entry.lunges = lunges_of(row);
        entry.root_motion_montage = row.value("root_motion_montage", false);
        if (const auto snap = row.find("target_snapshot_at"); snap != row.end() && snap->is_number())
            entry.target_snapshot_at = snap->get<float>();
        const auto events = [&row](const char* key) {
            std::vector<AbilityEvent> out;
            const auto it = row.find(key);
            if (it != row.end() && it->is_array())
                for (const auto& value : *it) {
                    AbilityEvent event{value.value("at", 0.0f), value.value("key", 0)};
                    event.existing = value.value("existing", false);
                    event.newest = value.value("newest", false);
                    for (const auto& key : value.value("additional_keys", nlohmann::json::array()))
                        if (key.is_number_integer()) event.also.push_back(key.get<int>());
                    event.targeting = value.value("targeting_key", 0);
                    event.duration = value.value("duration", 0.0f);
                    out.push_back(event);
                }
            std::sort(out.begin(), out.end(),
                      [](const auto& a, const auto& b) { return a.at < b.at; });
            return out;
        };
        entry.fires = events("fires");
        entry.hits = events("hits");
        entry.spawns = events("spawns");
        entry.effects = events("effects");
        const auto it = row.find("hit_windows");
        if (it != row.end() && it->is_array())
            for (const auto& value : *it)
                entry.windows.push_back({value.value("at", 0.0f),
                                         value.value("duration", 0.0f),
                                         value.value("key", 0),
                                         value.value("multiple_hits", false),
                                         value.value("interval", 0.0f),
                                         value.value("targeting_key", 0)});
        std::sort(entry.windows.begin(), entry.windows.end(),
                  [](const auto& a, const auto& b) { return a.at < b.at; });
        // An export written before the notify objects were read carries
        // bare times and no keys. Position then stands in for the key,
        // which is what the server matched on before it could read them:
        // right for an ability with one record per launch, a guess for
        // any other, and replaced the moment the file is written again.
        if (entry.fires.empty()) {
            int key = 0;
            for (const auto at : times("fire_times")) entry.fires.push_back({at, ++key});
        }
        if (entry.hits.empty())
            for (const auto at : times("hit_times")) entry.hits.push_back({at, 0});
        // A spawn's key is only in the notify object as well; the
        // containers know when, the client export knows which.
        if (entry.spawns.empty())
            for (const auto at : times("spawn_times")) entry.spawns.push_back({at, 0});
        const auto windows_of = [&](const nlohmann::json& from) {
            std::vector<AbilityWindow> out;
            const auto found = from.find("hit_windows");
            if (found != from.end() && found->is_array())
                for (const auto& value : *found)
                    out.push_back({value.value("at", 0.0f), value.value("duration", 0.0f),
                                   value.value("key", 0), value.value("multiple_hits", false),
                                   value.value("interval", 0.0f), value.value("targeting_key", 0)});
            return out;
        };
        const auto step_list = row.find("steps");
        entry.montages_read = step_list != row.end() && step_list->is_array();
        if (entry.montages_read)
            for (const auto& value : *step_list) {
                AbilityStep step;
                step.montage = value.value("montage", std::string{});
                const auto number = [&value](const char* key) {
                    const auto it = value.find(key);
                    return it != value.end() && it->is_number() ? it->get<float>() : 0.0f;
                };
                step.cast_end = number("cast_end");
                step.anim_end = number("anim_end");
                step.locks = locks_of(value);
                step.lunges = lunges_of(value);
                step.root_motion_montage = value.value("root_motion_montage", false);
                if (const auto snap = value.find("target_snapshot_at"); snap != value.end() && snap->is_number())
                    step.target_snapshot_at = snap->get<float>();
                const auto list = [&value](const char* key) {
                    std::vector<float> out;
                    const auto it = value.find(key);
                    if (it != value.end() && it->is_array())
                        for (const auto& one : *it)
                            if (one.is_number()) out.push_back(one.get<float>());
                    return out;
                };
                // A step's keys are read the way the row's are: the
                // containers' `hits` carry the notify object's HitKey
                // for every montage on disk, whichever weapon the
                // session held. Bare `hit_times` is the older export,
                // and position stands in for the key there.
                const auto keyed = [&value](const char* key) {
                    std::vector<AbilityEvent> out;
                    const auto it = value.find(key);
                    if (it != value.end() && it->is_array())
                        for (const auto& one : *it)
                            if (one.is_object()) {
                                AbilityEvent event{one.value("at", 0.0f), one.value("key", 0)};
                                event.existing = one.value("existing", false);
                                event.newest = one.value("newest", false);
                                for (const auto& key : one.value("additional_keys", nlohmann::json::array()))
                                    if (key.is_number_integer()) event.also.push_back(key.get<int>());
                                event.targeting = one.value("targeting_key", 0);
                                event.duration = one.value("duration", 0.0f);
                                out.push_back(event);
                            }
                    std::sort(out.begin(), out.end(),
                              [](const auto& a, const auto& b) { return a.at < b.at; });
                    return out;
                };
                step.fires = keyed("fires");
                step.hits = keyed("hits");
                step.spawns = keyed("spawns");
                step.effects = keyed("effects");
                for (const auto& one : value.value("conditional_branches", nlohmann::json::array()))
                    if (one.is_object())
                        step.conditional_branches.push_back({one.value("at", 0.0f), one.value("duration", 0.0f),
                                                            one.value("key", 0)});
                for (const auto& one : value.value("lingering", nlohmann::json::array()))
                    if (one.is_object())
                        step.zones.push_back({one.value("at", 0.0f), one.value("duration", 0.0f),
                                              one.value("key", 0)});
                int key = 0;
                if (step.fires.empty())
                    for (const auto at : list("fire_times")) step.fires.push_back({at, ++key});
                if (step.hits.empty())
                    for (const auto at : list("hit_times")) step.hits.push_back({at, 0});
                if (step.spawns.empty())
                    for (const auto at : list("spawn_times")) step.spawns.push_back({at, 0});
                step.windows = windows_of(value);
                for (const auto at : value.value("sections", nlohmann::json::array()))
                    step.sections.push_back(at.get<float>());
                step.section_names = value.value("section_names", std::vector<std::string>{});
                entry.steps.push_back(std::move(step));
            }
        for (const auto at : row.value("sections", nlohmann::json::array()))
            entry.sections.push_back(at.get<float>());
        entry.section_names = row.value("section_names", std::vector<std::string>{});
        if (entry.section_names.empty() && !entry.steps.empty())
            entry.section_names = entry.steps.front().section_names;
        if (entry.effects.empty() && !entry.steps.empty())
            entry.effects = entry.steps.front().effects;
        if (!entry.root_motion_montage && !entry.steps.empty())
            entry.root_motion_montage = entry.steps.front().root_motion_montage;
        if (!entry.target_snapshot_at && !entry.steps.empty())
            entry.target_snapshot_at = entry.steps.front().target_snapshot_at;
        entry.branch_times = times("branch_times");
        const auto projectiles = row.value("projectiles", nlohmann::json::array());
        int fallback_key = 0;
        for (const auto& projectile : projectiles) {
            ++fallback_key;
            entry.speeds[projectile.value("key", fallback_key)] = projectile.value("speed", 0.0f);
        }
        std::sort(entry.branch_times.begin(), entry.branch_times.end());
        // The client export writes one row per loaded montage of an
        // ability (`montage_index`, design generator); the
        // first montage is the ability's record, the others are kept
        // under their own key so `adopt_keys_from` finds them by
        // montage and `find(name)` still answers with the first.
        const int montage_index = row.value("montage_index", 0);
        if (montage_index > 0 && !entry.montage.empty())
            catalog.records_[name + "|" + entry.montage] = std::move(entry);
        else
            catalog.records_[name] = std::move(entry);
    }
    return catalog;
}

size_t TimingCatalog::fill_from(const TimingCatalog& other) {
    size_t added = 0;
    for (const auto& [name, timing] : other.records_) {
        if (name.find('|') != std::string::npos) continue;   // a further montage of an ability, not an ability
        if (records_.emplace(name, timing).second) ++added;
    }
    return added;
}

size_t TimingCatalog::adopt_speeds_from(const ProjectilePathCatalog& paths) {
    size_t adopted = 0;
    for (auto& [key, timing] : records_) {
        if (!timing.speeds.empty()) continue;
        // The map's key is the ability's name, or "name|montage" for a
        // further montage of a combo.
        const auto name = key.substr(0, key.find('|'));
        const auto* found = paths.find(name);
        if (!found) continue;
        for (const auto& path : *found)
            if (path.speed > 0 && path.key)
                timing.speeds.emplace(path.key, static_cast<float>(path.speed));
        if (!timing.speeds.empty()) ++adopted;
    }
    return adopted;
}

size_t TimingCatalog::adopt_speeds(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return 0;
    nlohmann::json document;
    input >> document;
    size_t adopted = 0;
    for (const auto& row : document.value("abilities", nlohmann::json::array())) {
        const auto name = row.value("name", std::string{});
        if (name.empty()) continue;
        for (auto& [key, timing] : records_) {
            if (!timing.speeds.empty()) continue;
            if (key != name && key.rfind(name + "|", 0) != 0) continue;
            for (const auto& entry : row.value("speeds", nlohmann::json::array())) {
                // Key zero is a key: an ability with one projectile its
                // montage fires without naming one carries it, and
                // `speed_of` answers for it like any other.
                const auto projectile = entry.value("key", -1);
                const auto speed = entry.value("speed", 0.0f);
                if (projectile >= 0 && speed > 0) timing.speeds.emplace(projectile, speed);
            }
            if (!timing.speeds.empty()) ++adopted;
        }
    }
    return adopted;
}

size_t TimingCatalog::adopt_keys_from(const TimingCatalog& other) {
    size_t adopted = 0;
    const auto same = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    // A key belongs to the montage asset: the notify object is the
    // asset's, whichever ability plays it. So a record is matched by
    // its name and, failing that, by its montage, and every step is
    // matched by its montage -- Quick Wit's Help step plays
    // `ABLT_Bard_QuickWit_Help`, which the client export knows only
    // under `Bard_Misc_QuickWit_Jest`, and its spawn key is the whole
    // difference between a help and a harm.
    std::map<std::string, const AbilityTiming*> by_montage;
    for (const auto& [name, timing] : other.records_)
        if (!timing.montage.empty()) by_montage.emplace(timing.montage, &timing);
    const auto adopt = [&](std::vector<AbilityEvent>& mine,
                           const std::vector<AbilityEvent>& theirs) {
        for (auto& event : mine) {
            // A key already read is left alone once a client event at
            // the same moment names the same one -- the two agree, so
            // there is nothing to adopt. Without this check, the first
            // client key within the window got pasted onto every
            // container event that close regardless, even one that had
            // already read a different key of its own -- Prismatic
            // Beam's four hits at 0.416 (keys 12-15) all became 12,
            // Amplified Explosion's four at 0.232 (keys 1-4) all became 1
            // (docs/open-defects.md, "Adopting keys pasted the first
            // client event onto every container event at a moment").
            if (event.key && std::any_of(theirs.begin(), theirs.end(),
                    [&](const auto& other) {
                        return same(event.at, other.at) && other.key == event.key;
                    }))
                continue;
            // What is left had no key of its own -- a bare hit or spawn,
            // key 0 -- or is a `fires` position guess, which is
            // non-zero but not a reading and is exactly what this exists
            // to replace, or disagrees with every client event at the
            // moment. Take the client event at that moment.
            for (const auto& other_event : theirs)
                if (same(event.at, other_event.at) && other_event.key) {
                    event.key = other_event.key;
                    event.existing = other_event.existing;
                    ++adopted;
                    break;
                }
        }
    };
    for (auto& [name, timing] : records_) {
        const auto found = other.records_.find(name);
        const AbilityTiming* theirs = found != other.records_.end() ? &found->second : nullptr;
        if (!theirs) {
            const auto by_asset = by_montage.find(timing.montage);
            if (by_asset != by_montage.end()) theirs = by_asset->second;
        }
        if (theirs) {
            adopt(timing.fires, theirs->fires);
            adopt(timing.hits, theirs->hits);
            adopt(timing.spawns, theirs->spawns);
        }
        // What is the ability's rather than the montage's -- its
        // projectiles' speeds, its own length -- only from its own record.
        if (found != other.records_.end()) {
            if (timing.speeds.empty()) timing.speeds = found->second.speeds;
            if (timing.branch_times.empty()) timing.branch_times = found->second.branch_times;
            if (timing.length <= 0) timing.length = found->second.length;
        }
        for (auto& step : timing.steps) {
            const auto by_asset = by_montage.find(step.montage);
            if (by_asset == by_montage.end()) continue;
            adopt(step.fires, by_asset->second->fires);
            adopt(step.hits, by_asset->second->hits);
            adopt(step.spawns, by_asset->second->spawns);
        }
    }
    return adopted;
}

const AbilityTiming* TimingCatalog::find(std::string_view ability) const {
    const auto it = records_.find(std::string(ability));
    return it == records_.end() ? nullptr : &it->second;
}

}  // namespace aoc::abilities
