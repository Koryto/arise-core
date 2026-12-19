#include "features/combat/net/pet_actor_view.h"

namespace aoc::net {

bool PetActorView::known(uint64_t current_generation) const {
    return opened && !retiring && actor.ObjectId && generation && generation == current_generation;
}

}  // namespace aoc::net
