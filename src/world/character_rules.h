#pragma once
#include "world/attributes.h"
#include <optional>
#include <string_view>
#include <cstdint>
namespace aoc::world {
struct CharacterBaseStats { AttributeSet attributes; float health, mana, stamina; };
// Unequipped CL439850 class rules; see verified-character-attributes.json.
// Shared by character snapshots and vital initialization/level transitions.
class CharacterRules {
public:
    static std::optional<CharacterBaseStats> base_stats(std::string_view name, uint32_t level);
};
}
