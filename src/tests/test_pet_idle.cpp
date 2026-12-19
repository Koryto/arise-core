// A pet told to Stay or Goto has no quarry, so it stops ticking; one stop
// update must end the run the client was last told about (world/pet_catalog.h).
#include "world/pet_catalog.h"
#undef NDEBUG
#include <cassert>

int main() {
    using aoc::world::pet_stop_due;
    assert(pet_stop_due(true, false));    // was running, now held: send idle
    assert(!pet_stop_due(false, false));  // already idle: nothing to send
    assert(!pet_stop_due(true, true));    // still has somewhere to go
    return 0;
}
