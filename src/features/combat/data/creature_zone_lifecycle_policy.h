#pragma once

#include "abilities/lingering_zone_catalog.h"

#include <string>
#include <string_view>
#include <vector>

namespace aoc::combat {

/// Lifecycle rules for creature-owned lingering zones (`AttachedOwner` / `AttachedSource` auras and melodies).
///
/// Retail creatures such as Bandit Musicians switch between mutually exclusive melodies
/// (`Bandit_Musician_ForebodingMelody_Lingering` vs `Bandit_Musician_GleefulMelody_Lingering`):
/// casting the new melody removes the previous melody's `*_Persist_Effect` marker and spawns the
/// new `AttachedOwner` lingering zone. Without replacing the superseded attached zone, both 60 s
/// zones overlap concurrently and keep applying conflicting effects.
class CreatureZoneLifecyclePolicy {
public:
    /// Extracts the shared aura stem from a persist/marker effect name by stripping
    /// `_Persist_Effect` or `_Effect`. Returns empty when the effect name has neither suffix.
    static std::string_view aura_stem_of_effect(std::string_view effect_name);

    /// Whether placing `incoming` on behalf of a creature supersedes an already-standing
    /// `existing` zone owned by the same creature.
    ///
    /// Replaces when both zones follow their owner (`follows_owner()`) and either:
    ///   1. Both share the same zone record (`existing.id == incoming.id`), preventing duplicate
    ///      stacked copies of the same attached creature aura, or
    ///   2. Any effect in `removed_effects` (from the casting hit's `removes` list) yields a
    ///      non-empty aura stem that matches `existing.name` (`<stem>_...`), allowing mutually
    ///      exclusive aura/melody families to cleanly end the prior zone and run its `end` hits.
    static bool should_replace_on_place(const aoc::abilities::LingeringZone& existing,
                                        const aoc::abilities::LingeringZone& incoming,
                                        const std::vector<std::string>& removed_effects);
};

}  // namespace aoc::combat
