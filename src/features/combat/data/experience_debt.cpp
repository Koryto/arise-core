#include "features/combat/data/experience_debt.h"
#include "world/character.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace aoc::combat {

int64_t experience_debt_span(const world::ExperienceSnapshot& experience) {
    // CL439850 GetPlayerXPForCurrentLevel (146A549A0) and
    // GetXPDebtRatio (146A5FB40): next cumulative threshold minus current.
    return experience.next_level && *experience.next_level > experience.level_start
        ? *experience.next_level - experience.level_start : 0;
}

double experience_debt_ratio(int64_t debt, const world::ExperienceSnapshot& experience) {
    const auto span = experience_debt_span(experience);
    // Native 146A5FB40 returns zero for zero span and does not clamp the ratio.
    return span ? static_cast<double>(debt) / static_cast<double>(span) : 0.0;
}

int64_t experience_debt_amount(const ExperienceDebtRates& profile, int64_t level_span,
                                     double corruption_tier, double corruption_multiplier,
                                     double debt_multiplier, bool combatant) {
    if (level_span <= 0) return 0;
    // CL439850 GameStatProfile ExperienceDebt (+D00), read from CacheDB:
    // reductions apply only without corruption. Keep the expression's double
    // arithmetic through its final native integer conversion (145E0D828).
    double multiplier = profile.base_ratio * corruption_multiplier;
    if (corruption_tier <= profile.non_corrupt_threshold) {
        multiplier *= debt_multiplier;
        if (combatant) multiplier *= profile.combatant_multiplier;
    }
    const double amount = multiplier * static_cast<double>(level_span);
    const double whole = std::trunc(amount);
    if (!std::isfinite(whole) || whole < std::numeric_limits<int32_t>::min()
        || whole > std::numeric_limits<int32_t>::max())
        throw std::invalid_argument("Experience debt expression is outside native int32 range");
    return static_cast<int32_t>(whole); // cvttsd2si: truncate toward zero.
}

int64_t experience_debt_after(int64_t debt, int64_t amount, int64_t cap) {
    // Native debt branch 146189039..907B: clamp an award to [0, cap], with
    // overflow taking the cap. Negative debt adjustments can clear it.
    debt = std::max<int64_t>(0, debt);
    cap = std::max<int64_t>(0, cap);
    if (amount > 0 && debt > std::numeric_limits<int64_t>::max() - amount) return cap;
    return std::clamp(debt + amount, int64_t{0}, cap);
}

ExperienceDebtRepayment repay_experience_debt(int64_t debt, int64_t grant) {
    if (debt < 0 || grant < 0) throw std::invalid_argument("Experience debt and grants must be nonnegative");
    // Native 146189282..934C: the grant pays debt 1:1 before any excess XP
    // reaches the existing level/cap path.
    const auto repayment = std::min(debt, grant);
    return {debt - repayment, grant - repayment};
}

}  // namespace aoc::combat

namespace aoc::world {

void Character::set_experience_debt(int64_t debt) {
    if (debt < 0) throw std::invalid_argument("Experience debt must be nonnegative");
    if (experience_debt_ == debt) return;
    experience_debt_ = debt;
    ++revision_;
}

}  // namespace aoc::world
