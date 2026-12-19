#include "features/combat/data/native_damage_school.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>

namespace aoc::combat {
namespace {
bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

struct Aspect {
    abilities::NpcSchool school;
    std::string_view stat;
};

std::optional<Aspect> aspect_of(std::string_view tag, bool hit) {
    using abilities::NpcSchool;
    // Installed DefaultCombat.ini's exact AspectedDamageStats keys. Native
    // GetHitInProgressDamageTags searches this map, not child-tag families
    // (docs/tank-fixes.md, weapon damage).
    for (const auto name : {"Slash", "Bleed", "Bludgeon", "Pierce"})
        if (same(tag, "Element.Physical." + std::string(name))) return Aspect{NpcSchool::Physical, name};
    for (const auto name : {"Arcane", "Fire", "Ice", "Lightning", "Necrotic", "Radiant", "Spirit"})
        if (same(tag, "Element.Magical." + std::string(name))) return Aspect{NpcSchool::Magical, name};
    // The two root tags are checked by the hit fallback, separately from
    // the aspect map. The item loop only searches the map.
    if (hit && same(tag, "Element.Physical")) return Aspect{NpcSchool::Physical, {}};
    if (hit && same(tag, "Element.Magical")) return Aspect{NpcSchool::Magical, {}};
    return std::nullopt;
}
}  // namespace

std::optional<NativeDamageSchool> item_damage_school(
    const std::vector<std::string>& hit_tags,
    const std::optional<std::vector<std::string>>& item_tags,
    double physical_power, double magical_power) {
    if (!item_tags) return std::nullopt;
    std::optional<Aspect> aspect;
    std::optional<abilities::NpcSchool> scaling;
    bool swapped = false;
    bool invalid = false;
    const auto scaling_of = [&](std::string_view tag) {
        if (scaling) return;
        if (same(tag, "ability.SwapStatScaling")) {
            // HighestScaling compares actual float stats; Physical wins
            // equality (native COMISS/SETAE, docs/tank-fixes.md).
            const auto physical = static_cast<float>(physical_power);
            const auto magical = static_cast<float>(magical_power);
            if (!std::isfinite(physical) || !std::isfinite(magical)) { invalid = true; return; }
            scaling = physical >= magical ? abilities::NpcSchool::Physical : abilities::NpcSchool::Magical;
            swapped = true;
        } else if (same(tag, "ability.PhysicalScalingOverride")) {
            scaling = abilities::NpcSchool::Physical;
        } else if (same(tag, "ability.MagicalScalingOverride")) {
            scaling = abilities::NpcSchool::Magical;
        }
    };
    // Native resolves aspect and scaling independently. Its item loop
    // keeps the latest matching aspect until both outputs are known;
    // its hit fallback fills only outputs the item did not resolve.
    for (const auto& tag : *item_tags) {
        if (const auto found = aspect_of(tag, false)) aspect = found;
        scaling_of(tag);
        if (invalid || (aspect && scaling)) break;
    }
    if (!invalid)
        for (const auto& tag : hit_tags) {
            if (!aspect) aspect = aspect_of(tag, true);
            scaling_of(tag);
            if (invalid || (aspect && scaling)) break;
        }
    if (invalid || !aspect) return std::nullopt;
    NativeDamageSchool result;
    result.school.defence = aspect->school;
    result.school.power = scaling.value_or(aspect->school);
    result.school.swapped = swapped;
    result.aspect = aspect->stat;
    return result;
}

}  // namespace aoc::combat
