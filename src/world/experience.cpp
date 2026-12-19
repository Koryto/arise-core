// Holds the bodies moved out of experience.h.
// The header's own file comment explains the thing.
#include "world/experience.h"

namespace aoc::world {

ExperienceCurve::ExperienceCurve(std::vector<int64_t> thresholds) : thresholds_(std::move(thresholds)) {
    if (thresholds_.empty() || thresholds_.front() != 0 ||
        thresholds_.size() > std::numeric_limits<uint32_t>::max())
        throw std::invalid_argument("Experience curve must start at zero");
    for (size_t i=1;i<thresholds_.size();++i)
        if (thresholds_[i] <= thresholds_[i-1])
            throw std::invalid_argument("Experience thresholds must increase");
}

bool ExperienceProgress::add_experience(int64_t amount) {
    if (amount < 0 || amount > std::numeric_limits<int64_t>::max()-total_)
        throw std::invalid_argument("Experience award is negative or overflows");
    return set_experience(total_+amount);
}

ExperienceSnapshot ExperienceProgress::snapshot() const {
    const auto level=curve_->level_for(total_);
    return {total_,level,curve_->minimum_for(level),level<curve_->max_level()
        ? std::optional<int64_t>(curve_->minimum_for(level+1)) : std::nullopt};
}

}  // namespace aoc::world
