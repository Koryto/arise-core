#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>
#include <utility>

namespace aoc::world {
// Immutable game rules, independent of packet formats and particular classes.
// Entry zero is the total XP needed for level one, not an XP cost per level.
class ExperienceCurve {
public:
    explicit ExperienceCurve(std::vector<int64_t> thresholds);
    uint32_t level_for(int64_t total) const {
        if (total < 0) throw std::invalid_argument("Experience must be nonnegative");
        return static_cast<uint32_t>(std::upper_bound(thresholds_.begin(),thresholds_.end(),total)-thresholds_.begin());
    }
    int64_t minimum_for(uint32_t level) const {
        if (!level || level > thresholds_.size()) throw std::invalid_argument("Unsupported experience level");
        return thresholds_[level-1];
    }
    uint32_t max_level() const { return static_cast<uint32_t>(thresholds_.size()); }
private:
    std::vector<int64_t> thresholds_;
};
struct ExperienceSnapshot {
    int64_t total = 0;
    uint32_t level = 1;
    int64_t level_start = 0;
    std::optional<int64_t> next_level;
};
class ExperienceProgress {
public:
    explicit ExperienceProgress(std::shared_ptr<const ExperienceCurve> curve, int64_t total=0)
        : curve_(std::move(curve)) {
        if (!curve_) throw std::invalid_argument("Experience curve is required");
        set_experience(total);
    }
    bool set_experience(int64_t total) {
        if (total < 0) throw std::invalid_argument("Experience must be nonnegative");
        const bool changed=total_!=total; total_=total; return changed;
    }
    bool add_experience(int64_t amount);
    bool set_level(uint32_t level) { return set_experience(curve_->minimum_for(level)); }
    ExperienceSnapshot snapshot() const;
private:
    std::shared_ptr<const ExperienceCurve> curve_;
    int64_t total_=0;
};
// What a grant does to one clock under a cap (docs/crafting.md C4): the
// total before and after it. Retail clamps a profession's XP at its
// certification's cap and discards the rest; a total already at or above the
// cap does not change at all (never lowered), and `capped` says the grant
// was cut. No cap, the whole amount lands.
struct LevelingGrant {
    int64_t before = 0;
    int64_t after = 0;
    bool capped = false;
    int64_t requested = 0;  // the amount asked, as it reached the cap (a custom item's multiplier applied)
    int64_t granted() const { return after - before; }
};
inline LevelingGrant capped_leveling_grant(int64_t before, int64_t amount, std::optional<int64_t> cap) {
    LevelingGrant grant{before, before, false, amount};
    if (amount <= 0) return grant;
    if (cap && before >= *cap) {
        grant.capped = true;
        return grant;
    }
    const int64_t room = cap ? *cap - before : std::numeric_limits<int64_t>::max() - before;
    grant.capped = cap && amount > room;
    grant.after = before + std::min(amount, room);
    return grant;
}
}
