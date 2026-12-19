// The world season (world/season.h, docs/seasons.md): GetSeason's quarter of the game year against retail's G values.
#include "world/season.h"
#undef NDEBUG
#include <cassert>
#include <iostream>

using namespace aoc::world;
namespace tod = aoc::world::time_of_day;

int main() {
    // ---- The quarters: 7884000 s = 91.25 game days. Day 0 of every year is Winter. ----------------------------
    assert(season_of(0.0) == Season::Winter);
    assert(season_of(7884000.0) == Season::Spring);
    assert(season_of(15768000.0) == Season::Summer);
    assert(season_of(23652000.0) == Season::Fall);
    assert(season_of(31535999.0) == Season::Fall);
    assert(season_of(31536000.0) == Season::Winter);   // the next year
    // The boundary goes through float: protocol-ref narrows the year's fraction (cvtsd2ss) before the * 4.0f, so
    // 0.2 s short of Spring already reads 0.25f; a whole second short is still Winter.
    assert(season_of(7883999.8) == Season::Spring);
    assert(season_of(7883999.0) == Season::Winter);

    // ---- Retail, February 2026: every ClientSetTime G of the five captures is Spring (docs/seasons.md) ---------
    for (const double g : {165741028.203, 165741154.458, 102550473.013, 102548925.390, 168678363.160})
        assert(season_of(g) == Season::Spring);
    // Our world clock counts from 00:00 of day 1157: year 3, day 1157 - 1095 = 62 of the Winter quarter.
    assert(season_of(tod::kBase) == Season::Winter);

    // ---- Day is the ETimeOfDayType::Day range, 06:00 to 18:00 -------------------------------------------------
    assert(season_time_at(tod::kBase + 6 * 3600).day);
    assert(!season_time_at(tod::kBase + 6 * 3600 - 60).day);   // 05:59
    assert(season_time_at(tod::kBase + 17 * 3600 + 3540).day);   // 17:59
    assert(!season_time_at(tod::kBase + 18 * 3600).day);
    assert((season_time_at(tod::kBase + 12 * 3600) == SeasonTime{Season::Winter, true}));

    // ---- Names ------------------------------------------------------------------------------------------------
    for (const Season s : {Season::Winter, Season::Spring, Season::Summer, Season::Fall})
        assert(parse_season(season_name(s)) == s);
    assert(!parse_season("winter"));
    assert(!parse_season(""));
    assert(!parse_season("Autumn"));

    std::cout << "test_world_season OK\n";
    return 0;
}
