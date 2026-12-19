#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "abilities/timing_catalog.h"

namespace aoc::combat {

struct SightBody {
    uint64_t cache_id = 0;
    std::array<double, 3> centre{};
    double half_height_cm = 0;
};

enum class SightPhase { Use, Hit };

struct SightCheck {
    SightBody observer;
    SightBody other;
    bool cached = false;
};

// Native use admission traces caster -> actual unit (protocol-ref),
// uncached. Hit validity traces actual recipient -> the supplied source
// (protocol-ref), cached. The caller supplies the record flag and proven
// source actor; this does not choose a field's or recursion's source.
// Missing actual unit means self/area/ground admission, never the unrelated
// active selection. The same rule applies to every class.
std::optional<SightCheck> hit_sight_check(SightPhase phase, bool required,
                                           const SightBody& source,
                                           const std::optional<SightBody>& recipient);

// HitKey and TargetingKey are separate native notify fields. Resolve only
// the notify that actually fired, including its additional hit keys and
// window ticks. A projectile's targeting is not its projectile key.
std::optional<int> notify_targeting_key(const aoc::abilities::AbilityTiming& timing,
                                          int animation, int hit_key, float montage, int projectile);

}  // namespace aoc::combat
