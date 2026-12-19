#include "features/nodes/data/node_level_names.h"

namespace aoc::world {

std::string node_level_name(uint8_t level) {
    switch (level) {
        case 0: return "Wilderness";
        case 1: return "Crossroads";
        case 2: return "Encampment";
        case 3: return "Village";
        case 4: return "Town";
        case 5: return "City";
        case 6: return "Metropolis";
        default: return "Unknown";
    }
}

}  // namespace aoc::world
