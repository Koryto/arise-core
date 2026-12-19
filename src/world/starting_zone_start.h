#pragma once
// Where a character with no checkpoint begins (docs/starter-quests.md, "Where a
// character begins"): the decision GameServer's starting_zone_spawn took inline
// until it became this, so that the rule can be driven without a database. It
// is given the starting areas (world/starting_zones.h), the starting_zone_spawns
// switch, the character, and a way to read that character's stored creation
// blob; it says which of six things is so, in the order they are asked:
//
//   Off          no character id, or the switch is off. The blob is not read.
//   NoZones      the catalog names no starting area (design/starting-zones.json
//                is missing or could not be read). The blob is not read.
//   Unreadable   reading the blob threw; `error` is what it said.
//   NoPick       the character has no blob, or the blob has no field 5 (or does
//                not read as a protobuf message).
//   UnknownPick  field 5 names no area the catalog has; `picked` is its text.
//   Start        `zone` is the area field 5 names and `start` one of its player
//                starts, the same one each time for the same character
//                (StartingZoneCatalog::start_for); `picked` is field 5.
//
// In every case but Start the configured spawn stands. The pointers point into
// the catalog that was given, and are good as long as it is.
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "world/starting_zones.h"

namespace aoc::world {

struct StartingZoneStart {
    enum class Outcome { Off, NoZones, Unreadable, NoPick, UnknownPick, Start };
    Outcome outcome = Outcome::Off;
    std::string picked;                  // field 5 (UnknownPick, Start)
    std::string error;                   // what the read threw (Unreadable)
    const StartingZone* zone = nullptr;  // Start
    const StartPoint* start = nullptr;   // Start: StartingZoneCatalog::start_for(*zone, character_id)
};

/// `create_info_hex` reads the character's stored CreateCharacterInfo (hex), or
/// answers none when it has none; it is called once, and not at all when the
/// answer is Off or NoZones. A std::exception it throws is the answer
/// Unreadable; anything else it throws passes through.
StartingZoneStart starting_zone_start(const StartingZoneCatalog& zones, bool spawns, std::string_view character_id,
                                      const std::function<std::optional<std::string>()>& create_info_hex);

}  // namespace aoc::world
