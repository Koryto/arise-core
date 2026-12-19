#pragma once
// A unit ability first uses an applicable selection, then its declared
// fallback. SelfOnly still has to pass ApplicableTargets: Protect excludes it.
#include "world/relationships.h"

#include <optional>
#include <string_view>

namespace aoc::abilities {

enum class UnitRecipient { None, Selected, Self };

UnitRecipient unit_recipient(std::optional<unsigned> applicable_targets, std::string_view fallback,
    const aoc::world::HitCandidate* selected, const aoc::world::HitCandidate& self);

}  // namespace aoc::abilities
