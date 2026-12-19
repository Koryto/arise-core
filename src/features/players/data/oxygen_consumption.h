#pragma once
// The reserve seconds a character under water loses per second: OxygenConsumptionRate, read off the character's own
// stat sheet (docs/breath.md, "The consumption rate"). Pure: the design data and the sheet's input are handed in.
//
// What retail asks. The tick (protocol-ref) takes the rate from GameStatProfile's `OxygenConsumptionRate`, an
// FAoCExpression (FGameStatProfileRecordBase +0x11B0, client type layout), and
// the record's text is
//
//     GetStat(GetOwner(),$#5365104778484440215:6064633940871678397$)
//
// (CacheDB table 134, record 0x636a8ad25678 "GameStatProfile", read with design generator; 6064633940871678397 is
// 0x5429e86ffa6f09bd, the stat OxygenConsumptionRate, design/stat-definitions.json:28216-28242: float, base "1", additive
// mods, display_as_percentage). So the rate IS the owner's stat, and the reserve falls by `rate * dt` (protocol-ref). The
// tick reads the value as `(float)max(value, 0)` and, when the expression cannot be evaluated, uses 1.0 (the f64 at
// protocol-ref); both are carried below. The static read of the client was done with the wire-spec tools (no
// docs/protocol notes file holds these functions).
#include <cstdint>

namespace aoc::stats {
class StatDesignData;
struct StatSheetInput;
}  // namespace aoc::stats

namespace aoc::players {

struct OxygenConsumptionConstants {
    // The stat OxygenConsumptionRate (design/stat-definitions.json:28216-28242), the id the profile's expression names.
    static constexpr uint64_t kStatId = 0x5429e86ffa6f09bdULL;
    // The rate retail falls back to when the expression cannot be evaluated: the f64 1.0 at protocol-ref (protocol-ref).
    static constexpr float kDefaultRate = 1.0f;
};

/// The character's OxygenConsumptionRate on its own sheet: `max(stat, 0)`, or kDefaultRate when the design has no such
/// stat, the sheet reports an error or the value is not a number. A water-breathing potion lowers it (its stat
/// modifier is negative, docs/breath.md), and a rate of ~0 breathes (`can_breathe`).
float oxygen_consumption_rate(const aoc::stats::StatDesignData& design, aoc::stats::StatSheetInput input);

}  // namespace aoc::players
