// Holds the bodies moved out of character_rules.h.
// The header declares them; nothing else changed.
#include "world/character_rules.h"

#include <array>
#include <cmath>

namespace aoc::world {

std::optional<CharacterBaseStats> CharacterRules::base_stats(std::string_view name, uint32_t level) {
        if (level < 1 || level > 50) return std::nullopt;
        constexpr std::array<float,50> curve{30.0f,68.0f,118.0f,152.0f,170.0f,186.0f,201.0f,215.0f,228.0f,240.0f,251.0f,262.0f,272.0f,282.0f,292.0f,301.0f,310.0f,319.0f,327.0f,335.0f,343.0f,351.0f,358.0f,366.0f,373.0f,380.0f,387.0f,393.0f,400.0f,406.0f,413.0f,419.0f,425.0f,431.0f,437.0f,442.0f,448.0f,454.0f,459.0f,465.0f,470.0f,475.0f,481.0f,486.0f,491.0f,496.0f,501.0f,506.0f,511.0f,516.0f};
        constexpr std::array<float,50> health_bonus{139.0f,208.0f,291.0f,385.0f,488.0f,599.0f,715.0f,838.0f,965.0f,1096.0f,1230.0f,1368.0f,1508.0f,1650.0f,1793.0f,1937.0f,2082.0f,2227.0f,2372.0f,2517.0f,2661.0f,2804.0f,2945.0f,3085.0f,3224.0f,3360.0f,3495.0f,3627.0f,3758.0f,3885.0f,4011.0f,4134.0f,4254.0f,4371.0f,4487.0f,4599.0f,4708.0f,4815.0f,4918.0f,5020.0f,5118.0f,5214.0f,5306.0f,5397.0f,5484.0f,5569.0f,5651.0f,5730.0f,5807.0f,5882.0f};
        std::array<float,6> factors{};
        float bonus = 0;
        if (name == "Bard") { factors = {0.8f, 0.8f, 1.0f, 1.3f, 1.2f, 1.0f}; bonus = 0.0f; }
        else if (name == "Cleric") { factors = {0.8f, 0.8f, 0.9f, 1.2f, 1.3f, 1.1f}; bonus = 0.0f; }
        else if (name == "Fighter") { factors = {1.3f, 1.0f, 1.2f, 0.8f, 0.8f, 1.0f}; bonus = 0.2f; }
        else if (name == "Mage") { factors = {0.8f, 0.8f, 0.8f, 1.3f, 1.1f, 1.3f}; bonus = 0.0f; }
        else if (name == "Ranger") { factors = {1.1f, 1.3f, 1.1f, 0.8f, 0.8f, 1.0f}; bonus = 0.0f; }
        else if (name == "Rogue") { factors = {1.2f, 1.2f, 1.1f, 0.8f, 0.8f, 1.0f}; bonus = 0.1f; }
        else if (name == "Summoner") { factors = {0.8f, 0.8f, 1.0f, 1.2f, 1.1f, 1.2f}; bonus = 0.0f; }
        else if (name == "Tank") { factors = {1.1f, 1.0f, 1.3f, 0.8f, 0.8f, 1.1f}; bonus = 0.3f; }
        else return std::nullopt;
        for (auto& factor : factors) factor = std::round(curve[level-1] * factor);
        const AttributeSet attributes(factors);
        // Preserve client rounding order: rounded attributes contribute first,
        // then the class HP bonus is added and the final maximum is rounded.
        return CharacterBaseStats{attributes,
            std::round(attributes.get(Attribute::Constitution)*3 + health_bonus[level-1]*bonus),
            attributes.get(Attribute::Mentality)*3, 100};
}

}  // namespace aoc::world
