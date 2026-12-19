#include "world/pet_stance.h"

namespace aoc::world {

void PetStanceMemory::remember(std::string_view kind, PetStance stance) {
    const auto it = stances_.find(kind);
    if (it != stances_.end()) it->second = stance;
    else stances_.emplace(std::string(kind), stance);
}

PetStance PetStanceMemory::recall(std::string_view kind) const {
    const auto it = stances_.find(kind);
    return it != stances_.end() ? it->second : PetStance::Defensive;
}

bool stop_after_commanded_skill(PetOrders& orders) {
    if (orders.stance != PetStance::Passive) return false;
    end_pet_override(orders);
    return true;
}

}  // namespace aoc::world
