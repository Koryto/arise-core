// Holds the bodies of basic_attack_wait.h; the header's file comment explains
// the rule.
#include "abilities/basic_attack_wait.h"

#include "abilities/ability_catalog.h"

namespace aoc::abilities {

bool is_basic_attack(std::string_view name) {
    return name.starts_with("WeaponCombo_") || name.starts_with("Old-WeaponCombo_");
}

bool basic_attack_waits(AnimationClock::time_point now, const AbilityDefinition* record, bool sitting, bool live,
                        AnimationClock::time_point free_at) {
    const bool basic = record && is_basic_attack(record->name);
    const bool held = record && record->held;
    return !basic && !held && !sitting && live && free_at > now;
}

}  // namespace aoc::abilities
