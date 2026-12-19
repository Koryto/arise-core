#include "features/players/data/oxygen_consumption.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"

namespace aoc::players {

float oxygen_consumption_rate(const aoc::stats::StatDesignData& design, aoc::stats::StatSheetInput input) {
    // A design without the stat cannot answer: the sheet would read an unknown stat as 0, which is "breathes", and a
    // character must not stop drowning because a data file is missing. Retail's own answer to a rate it cannot evaluate
    // is 1.0.
    if (!design.definition(OxygenConsumptionConstants::kStatId)) return OxygenConsumptionConstants::kDefaultRate;
    aoc::stats::StatSheet sheet(design, std::move(input));
    const float value = sheet.value(OxygenConsumptionConstants::kStatId);
    if (!sheet.errors().empty() || !std::isfinite(value)) return OxygenConsumptionConstants::kDefaultRate;
    return std::max(value, 0.0f);
}

}  // namespace aoc::players
