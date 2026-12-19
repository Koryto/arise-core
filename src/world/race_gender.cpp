// The bodies of world/race_gender.h's two parsers (docs/code-conventions.md, "Shape of the code"); the header's
// comments explain them.
#include "world/race_gender.h"

#include <cstddef>
#include <iterator>

namespace aoc::world {

namespace {
// `text` with a leading "<prefix>::" taken off, the spelling of an engine enum value in a Blueprint
// ("ECharacterRace::Dunir") against the bare name the generators write ("Dunir").
std::string_view without_enum_prefix(std::string_view text, std::string_view prefix) {
    if (text.size() > prefix.size() + 2 && text.substr(0, prefix.size()) == prefix &&
        text.substr(prefix.size(), 2) == "::")
        text.remove_prefix(prefix.size() + 2);
    return text;
}
}  // namespace

std::optional<uint8_t> parse_race(std::string_view text) {
    text = without_enum_prefix(text, "ECharacterRace");
    for (size_t race = 0; race < std::size(kRaceNames); ++race)
        if (kRaceNames[race] == text) return static_cast<uint8_t>(race);
    return std::nullopt;
}

std::optional<uint8_t> parse_gender(std::string_view text) {
    text = without_enum_prefix(text, "ECharacterGender");
    for (size_t gender = 0; gender < std::size(kGenderNames); ++gender)
        if (kGenderNames[gender] == text) return static_cast<uint8_t>(gender);
    return std::nullopt;
}

}  // namespace aoc::world
