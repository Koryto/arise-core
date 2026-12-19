// NpcPlacement::interactable is a Boxed<Interactable>: on the heap only
// while set, read like the std::optional it replaced, copied by value with
// the placement. The size claim is the reason the box exists (world/npc.h).
#include "world/npc.h"

#include <cassert>
#include <iostream>
#include <utility>

using aoc::world::NpcPlacement;

int main() {
    // The placement no longer carries the 912-byte Interactable inline.
    static_assert(sizeof(NpcPlacement) < 640, "NpcPlacement grew; the box is the reason it fits");

    NpcPlacement empty;
    assert(!empty.interactable);
    assert(!empty.interactable.has_value());
    const NpcPlacement empty_copy = empty;
    assert(!empty_copy.interactable);

    NpcPlacement vendor;
    vendor.interactable = NpcPlacement::Interactable{};
    vendor.interactable->component_def = 42;
    assert(vendor.interactable && vendor.interactable->component_def == 42);
    assert((*vendor.interactable).component_def == 42);
    assert(vendor.interactable.value().component_def == 42);

    // A copy owns its own value.
    NpcPlacement copy = vendor;
    copy.interactable->component_def = 7;
    assert(vendor.interactable->component_def == 42);
    assert(copy.interactable->component_def == 7);

    // Assignment too, and self-assignment keeps the value.
    NpcPlacement assigned;
    assigned = vendor;
    assigned.interactable->inputs[0] = 3;
    assert(vendor.interactable->inputs[0] == 0 && assigned.interactable->inputs[0] == 3);
    assigned = *&assigned;
    assert(assigned.interactable && assigned.interactable->inputs[0] == 3);

    // A move takes the value with it.
    NpcPlacement moved = std::move(copy);
    assert(moved.interactable && moved.interactable->component_def == 7);
    assert(!copy.interactable);

    // emplace and reset, as on the optional.
    moved.interactable.emplace().channeling = true;
    assert(moved.interactable->channeling && moved.interactable->component_def == 0);
    moved.interactable.reset();
    assert(!moved.interactable);

    std::cout << "test_npc_placement_box: all assertions passed\n";
    return 0;
}
