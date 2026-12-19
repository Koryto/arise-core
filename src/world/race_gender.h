#pragma once
// The race and gender of a character, in the numbers the game counts them in -- what a creature class's
// BaseCharacterInfo says (config/monsters/blueprints), what a starter NPC's retail class says
// (design/starter-npcs.json class_race / class_gender), what a customization blob carries
// (CharacterCustomizationCodec::race_gender), and what the dialogue language's GetRace answers.
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

namespace aoc::world {

/// ECharacterRace: Kaelar 0 ... Tulnar 8 (client type layout);
/// ECharacterGender: Male 0, Female 1 (:2484-2490). A class that sets neither is a Kaelar man: UCharacterInfo's Race and
/// Gender are ZeroConstructor properties (client type layout), so one a
/// Blueprint leaves alone holds its enum's first value.
struct RaceGender {
    uint8_t race = 0;
    uint8_t gender = 0;
    bool operator==(const RaceGender&) const = default;
};

inline constexpr std::string_view kRaceNames[] = {"Kaelar", "Vaelune", "Vek", "Renkai", "Empyrean",
                                                  "Pyrai", "Dunir", "Nikua", "Tulnar"};
inline constexpr std::string_view kGenderNames[] = {"Male", "Female"};

inline std::string_view race_name(uint8_t race) {
    return race < std::size(kRaceNames) ? kRaceNames[race] : std::string_view{};
}

/// "Dunir" or "ECharacterRace::Dunir" (the spelling of an engine enum value in a Blueprint) as the race's number;
/// nothing for a name that is not one of the nine.
std::optional<uint8_t> parse_race(std::string_view text);

/// "Female" or "ECharacterGender::Female" as the gender's number; nothing for a name that is neither.
std::optional<uint8_t> parse_gender(std::string_view text);

}  // namespace aoc::world
