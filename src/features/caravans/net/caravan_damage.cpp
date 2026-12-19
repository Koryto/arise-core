// ============================================================================
//  features/caravans/net/caravan_damage.cpp -- see caravan_damage.h and docs/caravans-kill.md.
// ============================================================================
#include "features/caravans/net/caravan_damage.h"

#include "features/caravans/wire/caravan_death_codec.h"
#include "features/pvp/data/pair_relationship.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::CaravanDeathCodec;
using aoc::protocol::emit::CaravanOpenCodec;
using aoc::protocol::emit::CaravanOpenParams;
using aoc::protocol::emit::CaravanStats;

namespace {

/// A health the wagon can have: a finite number above zero.
bool is_health(float value) { return std::isfinite(value) && value > 0.0f; }

}  // namespace

// ---- the body ------------------------------------------------------------------------------------------------------

WagonBody CaravanDamage::body(const CaravanOpenParams& wagon,
                              double physical_mitigation_rating,
                              double magical_mitigation_rating) {
    if (!wagon.actor.is_valid()) throw std::invalid_argument("a wagon's body needs its actor");
    const float max_health = wagon.stats.max_health;
    // The combat world counts in int32; the wagon's own 220681 is nowhere near it, and a number that does not fit is a defect of the caller's.
    if (!is_health(max_health) || max_health >= 2147483648.0f) throw std::invalid_argument("a wagon's body needs a MaxHealth an int32 holds");
    if (!is_health(wagon.stats.health)) throw std::invalid_argument("a wagon's body needs a Health above zero");

    WagonBody out;
    out.actor = wagon.actor.ObjectId;
    out.server_id = wagon.actor.ServerId;
    out.randomizer = wagon.actor.Randomizer;
    // The box a hit confirmation names: TrailerTargetCollision, not the actor (docs/caravans-kill.md P1).
    out.capsule_guid = CaravanOpenCodec::trailer_target_collision(wagon.actor).ObjectId;

    auto& placement = out.placement;
    placement.id = "caravan-wagon-" + std::to_string(out.actor);   // the combat world keys its log lines by it
    placement.dummy = true;                                         // no grudge, no AI, no regeneration, no burst
    placement.respawn_seconds = 0;                                  // a dead wagon never stands up
    placement.health = static_cast<int32_t>(std::lround(max_health));
    out.health = static_cast<int32_t>(std::lround(std::min(wagon.stats.health, max_health)));   // never above the MaxHealth the body is registered with
    placement.x_cm = wagon.x_cm;
    placement.y_cm = wagon.y_cm;
    placement.z_cm = wagon.z_cm;
    placement.yaw_deg = wagon.yaw_deg;
    placement.body_radius_cm = 450.0;                               // horse root + TrailerTargetCollision {280, 180, 200} behind it (#1157)
    out.physical_mitigation_rating = physical_mitigation_rating > 0.0 ? physical_mitigation_rating : 0.0;
    out.magical_mitigation_rating = magical_mitigation_rating > 0.0 ? magical_mitigation_rating : 0.0;
    return out;
}

aoc::world::RelationshipSide CaravanDamage::side(const CaravanOpenParams& wagon) {
    aoc::world::RelationshipSide out;
    out.instances.emplace();   // without it another event's Attacker meets the wagon on the record alone (RelationshipCatalog::resolve compares instances only when both sides have them)
    // The same call the server's `pair_permissions` makes for a character's list: the record once, with each instance it carries (the all-zero one for none).
    for (const auto& alignment : CaravanOpenCodec::alignments(wagon)) aoc::pvp::add_alignment(out, alignment);
    return out;
}

// ---- the state -----------------------------------------------------------------------------------------------------

CaravanDamage::TimePoint CaravanDamage::after(TimePoint from, double seconds) {
    return from + std::chrono::round<TimePoint::duration>(std::chrono::duration<double>(seconds));
}

CaravanDamage::Wagon* CaravanDamage::find(const std::string& wagon) {
    const auto it = std::find_if(wagons_.begin(), wagons_.end(), [&](const Wagon& w) { return w.key == wagon; });
    return it == wagons_.end() ? nullptr : &*it;
}

const CaravanDamage::Wagon* CaravanDamage::find(const std::string& wagon) const {
    const auto it = std::find_if(wagons_.begin(), wagons_.end(), [&](const Wagon& w) { return w.key == wagon; });
    return it == wagons_.end() ? nullptr : &*it;
}

bool CaravanDamage::stand(const std::string& wagon, const CaravanStats& stats) {
    if (wagon.empty() || !is_health(stats.health) || !is_health(stats.max_health) || find(wagon)) return false;
    Wagon held;
    held.key = wagon;
    held.state.max_health = stats.max_health;
    held.state.health = std::min(stats.health, stats.max_health);
    wagons_.push_back(std::move(held));
    return true;
}

CaravanDamage::HitOutcome CaravanDamage::hit(const std::string& wagon, float health, TimePoint now) {
    Wagon* held = find(wagon);
    if (!held) return HitOutcome::Unknown;
    State& state = held->state;
    if (state.phase != Phase::Standing) return HitOutcome::Dead;
    if (!std::isfinite(health)) return HitOutcome::Unchanged;

    const float next = std::clamp(health, 0.0f, state.max_health);
    if (next == state.health) return HitOutcome::Unchanged;

    // The state is set before the sink hears of it: the sink may come back to this component, and nothing of `held` is touched after the call.
    // The combat timer is the LAST hit's (INFERRED, caravan_damage.h): every hit that took Health moves it, so a wagon that is hit again stays in combat, and a lethal hit moves it only for a wagon already in combat.
    if (next <= 0.0f) {
        state.health = 0.0f;
        state.phase = Phase::Killed;
        state.died_at = now;
        held->crates_at = after(now, kCrateDelaySeconds);
        if (state.in_combat) held->combat_ends_at = after(now, kCombatEndsAfterSeconds);
        sink_.killed(wagon);
        return HitOutcome::Killed;
    }
    const bool took = next < state.health;
    const bool enters_combat = took && !state.in_combat;
    state.health = next;
    if (took) {
        state.in_combat = true;
        held->combat_ends_at = after(now, kCombatEndsAfterSeconds);
    }
    sink_.health_changed(wagon, next, enters_combat);
    return HitOutcome::Changed;
}

void CaravanDamage::advance(const std::string& key, TimePoint now, double world_seconds) {
    // The failure tick: the crates, the quest row, FadeStart. Once the crate delay is over; a refusal asks again later and leaves the wagon dead.
    Wagon* held = find(key);
    if (!held) return;
    if (held->state.phase == Phase::Killed && now >= held->crates_at) {
        const bool done = sink_.crates_down(key, world_seconds);
        held = find(key);
        if (!held) return;
        if (done) {
            held->state.phase = Phase::CratesDown;
            held->state.close_at = after(now, CaravanDeathCodec::kFadeStartAfterClockSeconds + kFadeSeconds);
        } else {
            held->crates_at = after(now, kRetrySeconds);
        }
    }

    // The speed restore: only for a wagon a hit put in combat, once per combat, 5.04 s after the last hit, whether the wagon stands or not and whether or not the crates are down.
    if (held->state.in_combat && now >= held->combat_ends_at) {
        held->state.in_combat = false;
        sink_.combat_ended(key);
        held = find(key);
        if (!held) return;
    }

    // The close: only ever from CratesDown, and the wagon is forgotten before the sink hears of it.
    if (held->state.phase == Phase::CratesDown && now >= held->state.close_at) {
        wagons_.erase(wagons_.begin() + (held - wagons_.data()));
        sink_.closed(key);
    }
}

void CaravanDamage::step(TimePoint now, double world_seconds) {
    // A dead wagon has a failure tick and a close to come, and any wagon in combat a restore: the others are not visited.
    std::vector<std::string> due;
    for (const auto& w : wagons_)
        if (w.state.phase != Phase::Standing || w.state.in_combat) due.push_back(w.key);
    for (const auto& key : due) advance(key, now, world_seconds);
}

bool CaravanDamage::forget(const std::string& wagon) {
    const auto it = std::find_if(wagons_.begin(), wagons_.end(), [&](const Wagon& w) { return w.key == wagon; });
    if (it == wagons_.end()) return false;
    wagons_.erase(it);
    return true;
}

std::optional<CaravanDamage::State> CaravanDamage::of_wagon(const std::string& wagon) const {
    const Wagon* held = find(wagon);
    if (!held) return std::nullopt;
    return held->state;
}

}  // namespace aoc::net
