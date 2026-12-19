#include "net/combat_log.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>

namespace aoc::net {

namespace {

double rounded(double value, double scale) { return std::round(value * scale) / scale; }

double unix_now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

}  // namespace

std::string combat_json(const CombatEvent& event) {
    using json = nlohmann::ordered_json;
    json out;
    out["t"] = rounded(event.t, 1000.0);
    out["ev"] = event.ev;
    if (event.cast_id) out["cast_id"] = *event.cast_id;
    if (event.use) out["use"] = *event.use;
    const auto text = [&](const char* key, const std::string& value) {
        if (!value.empty()) out[key] = value;
    };
    text("actor_id", event.actor_id);
    text("actor", event.actor);
    text("target_id", event.target_id);
    text("target", event.target);
    text("weapon", event.weapon);
    text("ability", event.ability);
    text("hit", event.hit);
    if (event.hit_key) out["hit_key"] = *event.hit_key;
    if (event.combo_step) out["combo_step"] = *event.combo_step;
    if (event.chain_press) out["chain_press"] = *event.chain_press;
    if (event.expect_finisher_press) out["expect_finisher_press"] = *event.expect_finisher_press;
    if (event.expect_extended_press) out["expect_extended_press"] = *event.expect_extended_press;
    if (event.is_finisher) out["is_finisher"] = *event.is_finisher;
    if (event.is_extended_finisher) out["is_extended_finisher"] = *event.is_extended_finisher;
    if (event.dmg) out["dmg"] = *event.dmg;
    if (event.heal) out["heal"] = rounded(*event.heal, 10.0);
    if (event.inputs) {
        json inputs;
        inputs["base"] = rounded(event.inputs->base, 10000.0);
        inputs["power"] = rounded(event.inputs->power, 100.0);
        inputs["mitigation"] = rounded(event.inputs->mitigation, 10000.0);
        inputs["level"] = rounded(event.inputs->level, 10000.0);
        inputs["mult"] = rounded(event.inputs->mult, 10000.0);
        out["inputs"] = inputs;
    }
    text("effect", event.effect);
    if (event.stacks) out["stacks"] = *event.stacks;
    if (event.duration) out["duration"] = rounded(*event.duration, 100.0);
    if (event.extended_by) out["extended_by"] = rounded(*event.extended_by, 100.0);
    if (event.remaining_before) out["remaining_before"] = rounded(*event.remaining_before, 100.0);
    text("source_ability", event.source_ability);
    text("kind", event.kind);
    if (event.value) out["value"] = rounded(*event.value, 10.0);
    text("reason", event.reason);
    text("point_type", event.point_type);
    if (event.spent) out["spent"] = *event.spent;
    if (event.granted) out["granted"] = *event.granted;
    const auto list = [&](const char* key, const std::vector<std::string>& values) {
        if (!values.empty()) out[key] = values;
    };
    list("expected", event.expected);
    list("added", event.added);
    list("removed", event.removed);
    list("missing", event.missing);
    return out.dump();
}

CombatLog& CombatLog::instance() {
    static CombatLog log;
    return log;
}

bool CombatLog::open(const std::string& path) {
    std::lock_guard lock(mutex_);
    std::error_code ignored;
    const auto folder = std::filesystem::path(path).parent_path();
    if (!folder.empty()) std::filesystem::create_directories(folder, ignored);
    file_.close();
    file_.clear();
    file_.open(path, std::ios::out | std::ios::trunc);
    out_ = file_.is_open() ? &file_ : nullptr;
    return out_ != nullptr;
}

void CombatLog::open_into(std::ostream& out) {
    std::lock_guard lock(mutex_);
    file_.close();
    out_ = &out;
}

void CombatLog::close() {
    std::lock_guard lock(mutex_);
    file_.close();
    out_ = nullptr;
}

bool CombatLog::is_open() const {
    std::lock_guard lock(mutex_);
    return out_ != nullptr;
}

void CombatLog::reset() {
    std::lock_guard lock(mutex_);
    last_id_ = 0;
    last_cast_.clear();
    uses_.clear();
    found_by_.clear();
    strays_.clear();
    stray_by_.clear();
    standing_.clear();
}

std::optional<long long> CombatLog::last_cast_of(const std::string& actor) const {
    std::lock_guard lock(mutex_);
    const auto it = last_cast_.find(actor);
    if (it == last_cast_.end()) return std::nullopt;
    return it->second;
}

std::string CombatLog::owner_of(long long cast_id) const {
    std::lock_guard lock(mutex_);
    const auto it = uses_.find(cast_id);
    return it == uses_.end() ? std::string() : it->second.actor;
}

std::string CombatLog::ability_of(long long cast_id) const {
    std::lock_guard lock(mutex_);
    const auto it = uses_.find(cast_id);
    return it == uses_.end() ? std::string() : it->second.ability;
}

long long CombatLog::remember_locked(const std::string& actor, const std::string& ability, const std::string& owner,
                                     long long use) {
    const long long id = ++last_id_;
    const UseKey key{owner, use};
    uses_[id] = {actor, ability, key};
    found_by_[key] = id;
    // This cast is the newest of its (who, use), so any id invented for that pair before it is spent: a line of that
    // pair now finds this cast, and the invented id cannot outlive it to name a later one.
    if (const auto stray = stray_by_.find(key); stray != stray_by_.end()) {
        strays_.erase(stray->second);
        stray_by_.erase(stray);
    }
    forget_locked(uses_, found_by_, kRememberedCasts);
    return id;
}

long long CombatLog::stray_locked(const std::string& actor, const std::string& ability, const std::string& owner,
                                 long long use) {
    const long long id = ++last_id_;
    const UseKey key{owner, use};
    strays_[id] = {actor, ability, key};
    stray_by_[key] = id;
    forget_locked(strays_, stray_by_, kRememberedStrays);
    return id;
}

void CombatLog::forget_locked(std::map<long long, Use>& uses, std::map<UseKey, long long>& found_by, std::size_t cap) {
    while (uses.size() > cap) {
        const auto oldest = uses.begin();
        // The entry names the newest cast of that (who, use), so a newer cast of the same pair keeps it: a client
        // that restarts its counter still finds its own cast, and a forgotten line never takes the key away.
        const auto found = found_by.find(oldest->second.key);
        if (found != found_by.end() && found->second == oldest->first) found_by.erase(found);
        uses.erase(oldest);
    }
}

const CombatLog::Use* CombatLog::use_of(long long cast_id) const {
    if (const auto found = uses_.find(cast_id); found != uses_.end()) return &found->second;
    if (const auto stray = strays_.find(cast_id); stray != strays_.end()) return &stray->second;
    return nullptr;
}

void CombatLog::emit(CombatEvent event) {
    std::lock_guard lock(mutex_);
    if (!out_ || event.ev.empty()) return;
    if (event.t == 0) event.t = unix_now();
    const std::string owner = event.actor_id.empty() ? event.actor : event.actor_id;
    if (event.ev == "cast") {
        if (event.use) {
            event.cast_id = remember_locked(event.actor, event.ability, owner, *event.use);
            last_cast_[event.actor] = *event.cast_id;
        }
    } else if (event.ev == "hit" || event.ev == "refuse" || event.ev == "miss") {
        if (event.use) {
            const UseKey key{owner, *event.use};
            const auto found = found_by_.find(key);
            long long cast_id = 0;
            if (found != found_by_.end()) {
                cast_id = found->second;
            } else {
                // No cast of this use in the window: an id of its own, so the file's numbers stay unique. It is
                // kept apart from the real casts, and the next real cast of this use is a new cast with a new id.
                const auto stray = stray_by_.find(key);
                cast_id = stray != stray_by_.end() ? stray->second
                                                   : stray_locked(event.actor, event.ability, owner, *event.use);
            }
            event.cast_id = cast_id;
            if (const Use* use = use_of(cast_id)) {
                if (event.actor.empty()) event.actor = use->actor;
                if (event.ability.empty()) event.ability = use->ability;
            }
        }
    } else if (event.ev == "effect_apply" || event.ev == "effect_refresh") {
        const auto key = std::make_pair(event.target, event.effect);
        if (event.ev == "effect_apply" && standing_.count(key)) event.ev = "effect_refresh";
        if (!event.cast_id && !event.actor.empty()) {
            if (const auto last = last_cast_.find(event.actor); last != last_cast_.end()) event.cast_id = last->second;
        }
        if (event.cast_id) standing_[key] = *event.cast_id;
        else standing_[key] = 0;
    } else if (event.ev == "effect_expire") {
        const auto key = std::make_pair(event.target, event.effect);
        if (const auto it = standing_.find(key); it != standing_.end()) {
            if (it->second) event.cast_id = it->second;
            standing_.erase(it);
        }
    } else if (event.ev == "effect_recv") {
        if (!event.cast_id && !event.actor.empty()) {
            if (const auto last = last_cast_.find(event.actor); last != last_cast_.end()) event.cast_id = last->second;
        }
    }
    write_locked(event);
}

void CombatLog::write_locked(const CombatEvent& event) {
    *out_ << combat_json(event) << '\n';
    out_->flush();
}

}  // namespace aoc::net
