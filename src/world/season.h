#pragma once
// The world season: a quarter of the game year (docs/seasons.md). Pure arithmetic on the game clock G that
// world_time.h keeps, no I/O.
//
// UVerraDateUtils::GetSeason(double GameTime), native body protocol-ref (protocol notes): the
// foliage lifecycle multiplier (protocol-ref), the population filter's Seasons (protocol-ref) and the AI expression
// IsSeason (protocol-ref) all read it on the game clock.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

#include "world/world_time.h"

namespace aoc::world {

/// ESeason (client type layout): Winter 0, Spring 1, Summer 2, Fall 3.
enum class Season : uint8_t { Winter = 0, Spring = 1, Summer = 2, Fall = 3 };

namespace season_time {
/// 1 / 31536000, a year of 365 game days: f64 at [protocol-ref], protocol notes
inline constexpr double kInverseYear = 3.1709791983764586e-08;
/// 31536000.0: f64 at [protocol-ref], protocol notes
inline constexpr double kYear = 31536000.0;
}  // namespace season_time

/// The season at game time `game`, step for step what protocol-ref does: years = trunc(G * 1/year) in 32 bits, the
/// fraction of the year in double then narrowed to float (cvtsd2ss), times 4.0f (f32 at [protocol-ref]), truncated.
inline Season season_of(double game) {
    const int years = static_cast<int>(game * season_time::kInverseYear);
    const float year_fraction = static_cast<float>((game - years * season_time::kYear) * season_time::kInverseYear);
    // ponytail: retail returns the raw trunc(f * 4), so an instant that rounds f up to 1.0f would read 4 (cCount);
    // clamped to Fall here, ceiling is one float step per year. Same clamp covers a negative G.
    return static_cast<Season>(std::clamp(static_cast<int>(year_fraction * 4.0f), 0, 3));
}

/// What the foliage lifecycle reads: the season and whether it is day (IsTimeOfDay(G, Day), protocol-ref).
struct SeasonTime {
    Season season = Season::Winter;
    bool day = true;
    bool operator==(const SeasonTime&) const = default;
};

/// The ETimeOfDayType::Day range of CacheDB table 329, 06:00 to 18:00 (kRanges[1] in world_time.h).
inline SeasonTime season_time_at(double game) {
    return {season_of(game), time_of_day::hour_in(time_of_day::hour_of(game), 6.0, 18.0)};
}

inline std::string_view season_name(Season season) {
    switch (season) {
        case Season::Winter: return "Winter";
        case Season::Spring: return "Spring";
        case Season::Summer: return "Summer";
        case Season::Fall: return "Fall";
    }
    return "Winter";
}

/// The ESeason names the design data uses (exact spelling, as the enum's), nullopt for anything else.
inline std::optional<Season> parse_season(std::string_view name) {
    for (const Season season : {Season::Winter, Season::Spring, Season::Summer, Season::Fall})
        if (name == season_name(season)) return season;
    return std::nullopt;
}

}  // namespace aoc::world
