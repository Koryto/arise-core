#include "world/starting_zone_start.h"

#include <exception>

namespace aoc::world {

StartingZoneStart starting_zone_start(const StartingZoneCatalog& zones, bool spawns, std::string_view character_id,
                                      const std::function<std::optional<std::string>()>& create_info_hex) {
    using Outcome = StartingZoneStart::Outcome;
    StartingZoneStart result;
    if (character_id.empty() || !spawns) return result;
    if (zones.empty()) {
        result.outcome = Outcome::NoZones;
        return result;
    }
    std::optional<std::string> blob;
    try {
        blob = create_info_hex();
    } catch (const std::exception& ex) {
        result.outcome = Outcome::Unreadable;
        result.error = ex.what();
        return result;
    }
    const auto picked = blob ? create_info_starting_zone(*blob) : std::nullopt;
    if (!picked) {
        result.outcome = Outcome::NoPick;
        return result;
    }
    result.picked = *picked;
    const auto* zone = zones.find(*picked);
    if (!zone) {
        result.outcome = Outcome::UnknownPick;
        return result;
    }
    result.outcome = Outcome::Start;
    result.zone = zone;
    result.start = &StartingZoneCatalog::start_for(*zone, character_id);
    return result;
}

}  // namespace aoc::world
