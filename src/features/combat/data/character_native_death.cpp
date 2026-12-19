#include "world/character.h"

#include <cmath>
#include <stdexcept>

namespace aoc::world {

NativeDeathScopes::Token Character::begin_native_death_scope(uint64_t instigator) {
    if (!native_death_scopes_.active() && native_death_notices_.empty()) {
        native_unknown_death_origin_ = false;
        native_known_death_origin_ = false;
    }
    return native_death_scopes_.begin(native_stats_dead(), instigator);
}

std::optional<Character::NativeDeathNotice> Character::release_native_death_scope(
    NativeDeathScopes::Token token, const NativeDeathScopes::ActorValid& actor_valid) {
    const auto death = native_death_scopes_.release(token, native_stats_dead(), actor_valid);
    if (!death) return std::nullopt;
    // OnDeathInternal runs effects before the actor death delegate.
    if (++native_death_notice_next_ == 0)
        throw std::overflow_error("native death notice token exhausted");
    const bool known = native_known_death_origin_ && !native_unknown_death_origin_;
    const auto cause = known ? death->instigator : 0;
    native_unknown_death_origin_ = false;
    native_known_death_origin_ = false;
    native_death_notices_.emplace(native_death_notice_next_, std::make_pair(cause, known));
    return NativeDeathNotice{native_death_notice_next_, cause, known};
}

Character::NativeDeathCompletion Character::finish_native_death_notice(
    const NativeDeathNotice& notice, const NativeDeathScopes::ActorValid& actor_valid) {
    const auto found = native_death_notices_.find(notice.token);
    if (found == native_death_notices_.end()
        || found->second != std::make_pair(notice.instigator, notice.cause_known))
        throw std::logic_error("native death notice is not pending");
    if (dead_) {
        native_death_notices_.erase(found);
        return {};
    }
    // BaseDeath146B36310..39C creates a known-null-instigator local scope,
    // forces cached Health to0, sets the actor bit, then releases that scope.
    // If OwnerDies healed first, that local scope can emit another Stats
    // OnDeath. The repeated notice still runs effects, but actorDead vetoes
    // a second actor transition146B576F0..708.
    const auto local = begin_native_death_scope(0);
    native_known_death_origin_ = true; // actual BaseDeath known-null Health write
    native_unknown_death_origin_ = false;
    health_.set_current(0);
    mark_dead();
    native_death_notices_.erase(notice.token);
    return {true, release_native_death_scope(local, actor_valid)};
}

void Character::damage_native(NativeDeathScopes::Token scope, float amount, float floor) {
    if (!native_death_scopes_.owns_component(scope))
        throw std::logic_error("native Health commit has no live admitted target scope");
    const bool previous = native_known_health_write_;
    native_known_health_write_ = true;
    struct Restore { bool& value; bool previous; ~Restore() { value = previous; } } restore{
        native_known_health_write_, previous};
    record_health_hit(-amount);
    damage(amount, floor);
}

float Character::take_native(NativeDeathScopes::Token scope, Vital which, float amount) {
    if (!native_death_scopes_.owns_component(scope))
        throw std::logic_error("native pool commit has no live admitted target scope");
    if (which == Vital::Health)
        throw std::invalid_argument("native Health commits use damage_native");
    return take(which, amount);
}

void Character::settle_death(float health_before) {
    if (native_death_scopes_.active() || !native_death_notices_.empty()) {
        // A legacy nested write is not granted the outer hit's instigator.
        // Only a positive-to-StatsDead Health transition changes this cause;
        // a later known lethal transition after a heal replaces uncertainty.
        if (health_before > 1.0e-8f && native_stats_dead()) {
            native_unknown_death_origin_ = !native_known_health_write_;
            native_known_death_origin_ = native_known_health_write_;
        }
        return;
    }
    if (dead_ || health_.snapshot().current > 0) return;
    mark_dead();
}

bool Character::native_stats_dead() const {
    // StatsComponent.IsDead14612D360: abs Health <= SMALL_NUMBER1e-8.
    // ApplicableLifeState1461282C0 uses the separate character actor bit.
    return std::abs(health_.snapshot().current) <= 1.0e-8f;
}

void Character::mark_dead() {
    dead_ = true;
    died_at_ = std::chrono::steady_clock::now();
    mana_.set_current(0);
    effect_stats_["DelayedDamage"] = 0.0f;
    ++revision_;
}

} // namespace aoc::world
