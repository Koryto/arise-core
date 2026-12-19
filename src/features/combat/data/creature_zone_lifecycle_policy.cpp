#include "features/combat/data/creature_zone_lifecycle_policy.h"

namespace aoc::combat {

std::string_view CreatureZoneLifecyclePolicy::aura_stem_of_effect(std::string_view effect_name) {
    constexpr std::string_view kPersistSuffix = "_Persist_Effect";
    constexpr std::string_view kEffectSuffix = "_Effect";
    if (effect_name.ends_with(kPersistSuffix)) {
        return effect_name.size() > kPersistSuffix.size()
                   ? effect_name.substr(0, effect_name.size() - kPersistSuffix.size())
                   : std::string_view{};
    }
    if (effect_name.ends_with(kEffectSuffix)) {
        return effect_name.size() > kEffectSuffix.size()
                   ? effect_name.substr(0, effect_name.size() - kEffectSuffix.size())
                   : std::string_view{};
    }
    return {};
}

bool CreatureZoneLifecyclePolicy::should_replace_on_place(const aoc::abilities::LingeringZone& existing,
                                                          const aoc::abilities::LingeringZone& incoming,
                                                          const std::vector<std::string>& removed_effects) {
    if (!existing.follows_owner() || !incoming.follows_owner()) {
        return false;
    }
    if (existing.id != 0 && existing.id == incoming.id) {
        return true;
    }
    for (const auto& removed : removed_effects) {
        const std::string_view stem = aura_stem_of_effect(removed);
        if (stem.empty()) {
            continue;
        }
        if (existing.name.size() > stem.size() && existing.name.starts_with(stem) &&
            existing.name[stem.size()] == '_') {
            return true;
        }
    }
    return false;
}

}  // namespace aoc::combat
