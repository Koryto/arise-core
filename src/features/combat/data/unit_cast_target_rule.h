#pragma once

#include <filesystem>
#include <string_view>

namespace aoc::abilities {
struct AbilityDefinition;
class TargetingCatalog;
}

namespace aoc::combat {

struct UnitCastTargetRule {
    bool handled = false;
    bool self = false;
    bool friendly = false;
    bool enemy = false;
};

// Unit casts need the selected actor in ReplicatedActiveAbilities::Targets.
// Ground and caster-area casts keep their own transform/volume routing.
UnitCastTargetRule unit_cast_target_rule(const abilities::AbilityDefinition& ability,
                                           const abilities::TargetingCatalog& targeting);

void load_body_montage_rules(const std::filesystem::path& path);

bool body_montage_allowed(std::string_view ability_name, bool self_target);

}  // namespace aoc::combat
