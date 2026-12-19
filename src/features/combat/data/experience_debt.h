#pragma once
#include <cstdint>

namespace aoc::world { struct ExperienceSnapshot; }

namespace aoc::combat {

// GameStatProfile's native death expression, supplied from runtime design data.
struct ExperienceDebtRates {
    double base_ratio = 0;
    double non_corrupt_threshold = 0;
    double combatant_multiplier = 0;
};

struct ExperienceDebtRepayment {
    int64_t debt = 0;
    int64_t experience = 0;
};

int64_t experience_debt_span(const world::ExperienceSnapshot& experience);
double experience_debt_ratio(int64_t debt, const world::ExperienceSnapshot& experience);
int64_t experience_debt_amount(const ExperienceDebtRates& profile, int64_t level_span,
                                     double corruption_tier, double corruption_multiplier,
                                     double debt_multiplier, bool combatant);
int64_t experience_debt_after(int64_t debt, int64_t amount, int64_t cap);
ExperienceDebtRepayment repay_experience_debt(int64_t debt, int64_t grant);

}  // namespace aoc::combat
