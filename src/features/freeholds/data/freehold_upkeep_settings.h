#pragma once
// config/freeholds.json: weekly freehold upkeep configuration and tiered billing rules.
// Costs are configured in whole gold per freehold size variant (_S_ Small, _M_ Medium, _L_ Large),
// scaled at billing time by the operator's `freehold_upkeep` live rate (0 = paused, 1 = configured, up to 10x).
#include "features/freeholds/data/freehold_layout.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace aoc::freeholds {

struct FreeholdUpkeepSettings {
    static constexpr int64_t kCopperPerGold = 10000;
    static constexpr int64_t kCopperPerSilver = 100;
    static constexpr int32_t kMinPeriodSeconds = 60;
    static constexpr int32_t kMinGraceSeconds = 60;
    static constexpr int32_t kMinCheckIntervalSeconds = 10;

    bool enabled = true;
    int32_t period_seconds = 604800;         // 7 days
    int32_t grace_seconds = 604800;          // 7 days
    int32_t check_interval_seconds = 300;    // 5 minutes
    int64_t gold_small = 10;                 // Small (_S_): 10g
    int64_t gold_medium = 15;                // Medium (_M_): 15g
    int64_t gold_large = 25;                 // Large (_L_): 25g

    bool operator==(const FreeholdUpkeepSettings&) const = default;

    /// Loads `config/freeholds.json`; returns defaults when the file does not exist or cannot be parsed (logging a warning).
    static FreeholdUpkeepSettings load(const std::filesystem::path& path);

    /// Parses a JSON string; returns nullopt and sets `error` on malformed JSON or invalid values.
    static std::optional<FreeholdUpkeepSettings> parse(const std::string& json_text, std::string* error = nullptr);

    /// Base weekly cost in whole gold for `variant` (defaults to `gold_small` when variant is unknown).
    int64_t base_gold(std::optional<FreeholdVariant> variant) const;

    /// Weekly bill in copper for `variant` after applying `live_rate_factor`. Returns 0 when disabled or rate <= 0.
    int64_t bill_copper(std::optional<FreeholdVariant> variant, double live_rate_factor) const;

    /// Human-readable variant label ("Small", "Medium", "Large", or "Unknown").
    static const char* variant_label(std::optional<FreeholdVariant> variant);

    /// Formats a copper amount as "Xg Ys Zc" (omitting zero lower components when cleanly divisible).
    static std::string format_copper(int64_t copper);

    /// Formats a remaining duration in seconds as "Xd Yh", "Xh Ym", "Xm", or "due now".
    static std::string format_remaining(int64_t seconds);

    /// Formats Unix epoch seconds as "YYYY-MM-DD HH:MM:SS UTC".
    static std::string utc_text(int64_t unix_seconds);
};

}  // namespace aoc::freeholds
