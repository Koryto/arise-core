#pragma once
// Read-only hot-path interrupt queries over a seated character's live status
// effects, executed inside WorldState::read(...) without copying the
// StatusEffect vector or a full CharacterSnapshot on every combat tick.

#include <chrono>

namespace aoc::abilities {
class CrowdControlRecordCatalog;
class EffectRecordCatalog;
struct AbilityDefinition;
}  // namespace aoc::abilities

namespace aoc::world {
class Character;
}  // namespace aoc::world

namespace aoc::combat {

/// Evaluates whether a seated character currently holds a standing crowd-control
/// lock or an active ability-disabling effect capable of interrupting running
/// casts or Bard music.
///
/// Designed to run in-place inside `WorldState::read(...)` so ordinary buffs
/// (food, rested XP, road speed, auras, stances) never trigger a full
/// `CharacterSnapshot` deep copy or a `StatusEffect` vector copy on the 62.5 Hz
/// combat loop.
class CharacterInterruptProbe final {
public:
    /// Returns true when an active Bard music use must terminate now: the caster
    /// is dead, holds a standing lock (`world::standing_lock`), or holds an
    /// active crowd-control effect whose ability-disable filter matches
    /// `music_ability`.
    static bool should_end_music(const world::Character& character,
                                 const abilities::AbilityDefinition* music_ability,
                                 const abilities::EffectRecordCatalog& effects,
                                 const abilities::CrowdControlRecordCatalog& crowd_control,
                                 std::chrono::steady_clock::time_point now);

    /// Conservative O(effects) pre-check before taking a full `CharacterSnapshot`
    /// to cancel running `use_receipts`. Returns false when the character is dead
    /// (handled by the death path, matching `interrupt_locked_uses`) or has no
    /// standing lock and no active effect carrying a valid ability-disabling
    /// `CrowdControlRecord` (`disables_abilities() && ability_disable_id != 0`
    /// with either a live expiry or `infinite_duration`).
    static bool has_potential_interrupt(const world::Character& character,
                                        const abilities::EffectRecordCatalog& effects,
                                        const abilities::CrowdControlRecordCatalog& crowd_control,
                                        std::chrono::steady_clock::time_point now);
};

}  // namespace aoc::combat
