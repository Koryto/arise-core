#pragma once
// The retail rules a weapon combo follows around its hits, read from the
// client's combo data (weapon-combos.txt, combo-formulas.txt) and pinned by
// test_weapon_conformance: how long a swing chain waits before it starts over,
// what makes the extended finisher part of the chain, and how a swing that
// strikes several creatures shares its damage among them.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

/// Every live weapon combo "resets after 2 s without a press".
constexpr double kComboResetSeconds = 2.0;

/// The combo count a press stands at: it goes up by one for each press and
/// starts again at 0 once more than `kComboResetSeconds` passed since the last.
class ComboCounter {
public:
    int press(double at_seconds) {
        if (last_ && at_seconds - *last_ > kComboResetSeconds) count_ = 0;
        last_ = at_seconds;
        return count_++;
    }

private:
    int count_ = 0;
    std::optional<double> last_;
};

/// Extracts every `$#<type>:<guid>$` record id referenced by an equation such as
/// `WeaponCombo_ExtendedFinisherProcEligible` (design/stat-equations.json).
inline std::vector<uint64_t> equation_record_ids(std::string_view equation_source) {
    std::vector<uint64_t> out;
    size_t pos = 0;
    while ((pos = equation_source.find("$#", pos)) != std::string_view::npos) {
        const auto colon = equation_source.find(':', pos + 2);
        const auto end = equation_source.find('$', colon == std::string_view::npos ? pos + 2 : colon + 1);
        if (colon == std::string_view::npos || end == std::string_view::npos || colon >= end) break;
        uint64_t id = 0;
        bool valid = end > colon + 1;
        for (size_t i = colon + 1; i < end && valid; ++i) {
            const char c = equation_source[i];
            if (c < '0' || c > '9') valid = false;
            else id = id * 10 + static_cast<uint64_t>(c - '0');
        }
        if (valid && id != 0 && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
        pos = end + 1;
    }
    return out;
}

/// `WeaponCombo_ExtendedFinisherProcEligible`: the character bought one of
/// the extended-finisher skill ids named by the design equation, and only then
/// does the chain run one hit longer.
inline bool extended_finisher_picked(const std::vector<uint64_t>& standing_skill_ids,
                                     const std::vector<uint64_t>& eligible_skill_ids) {
    for (const auto skill : standing_skill_ids)
        if (std::find(eligible_skill_ids.begin(), eligible_skill_ids.end(), skill) != eligible_skill_ids.end())
            return true;
    return false;
}

/// `WeaponCombo_TargetCountScaling`: a swing's hit deals its full damage to
/// the primary target, and to any other creature it strikes 0.5, falling to
/// 0.25 once five are hit (`targets` counts every creature the hit strikes).
inline double target_count_scale(bool primary, int targets) {
    if (primary) return 1.0;
    const double spread = std::min(static_cast<double>(std::max(targets, 1) - 1) / 4.0, 1.0);
    return 0.5 + (0.25 - 0.5) * spread;
}

/// Only melee weapon combos multiply an area hit by WeaponCombo_TargetCountScaling. The book picks its primary
/// share from its own split rows (GetSource() == GetTarget()), and bows and wands are not that formula.
inline bool uses_target_count_scale(std::string_view ability_name) {
    return ability_name.rfind("WeaponCombo_Melee_", 0) == 0;
}

/// Full damage unless this is a melee area hit with more than one creature in it.
inline int32_t scaled_area_damage(std::string_view ability_name, int32_t damage, bool primary, int targets) {
    if (damage <= 0 || targets < 2 || !uses_target_count_scale(ability_name)) return damage;
    return std::max(1, static_cast<int32_t>(std::lround(
        static_cast<double>(damage) * target_count_scale(primary, targets))));
}

/// One body a weapon area hit actually caught. Positions are the body's, used only to pick the closest.
struct AreaStrike {
    uint64_t actor = 0;
    double x = 0;
    double y = 0;
};

/// Primary is the selected creature if the hit caught it, else the closest to the caster. A selection that the
/// hit missed does not take the primary share. Nothing targeted and an empty catch yields 0.
inline uint64_t area_primary(const std::vector<AreaStrike>& caught, double caster_x, double caster_y,
                             uint64_t selected) {
    uint64_t closest = 0;
    double nearest = 0;
    bool selected_caught = false;
    for (const auto& one : caught) {
        if (selected && one.actor == selected) selected_caught = true;
        const double away = std::hypot(one.x - caster_x, one.y - caster_y);
        if (!closest || away < nearest) {
            closest = one.actor;
            nearest = away;
        }
    }
    return selected_caught ? selected : closest;
}

}  // namespace aoc::abilities
