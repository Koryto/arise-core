// Edge cases, boundaries, sequence wrap, and ahead-acknowledgements for the world traffic burst window.
#include "net/connection/world_traffic_window.h"

#include "net/connection/reliable_resend.h"
#undef NDEBUG
#include <cassert>
#include <iostream>

using aoc::net::world_traffic_has_room;

int main() {
    // Window boundary away from zero: room at gap 127 (kWorldTrafficWindow - 1), closed at 128 and 129.
    assert(world_traffic_has_room(1127, 1000));
    assert(!world_traffic_has_room(1128, 1000));
    assert(!world_traffic_has_room(1129, 1000));

    // Gap of 129 (kWorldTrafficWindow + 1) at base 0 is strictly outside the window.
    assert(!world_traffic_has_room(129, 0));

    // Equal sequences (gap 0, fully acknowledged) have room at arbitrary positions.
    assert(world_traffic_has_room(1, 1));
    assert(world_traffic_has_room(500, 500));
    assert(world_traffic_has_room(8192, 8192));
    assert(world_traffic_has_room(0x3FFF, 0x3FFF));

    // 14-bit wrap from 0x3FFF: gap 1 and 127 have room, 128 and 129 do not.
    assert(world_traffic_has_room(0, 0x3FFF));
    assert(world_traffic_has_room(126, 0x3FFF));
    assert(!world_traffic_has_room(127, 0x3FFF));
    assert(!world_traffic_has_room(128, 0x3FFF));

    // 14-bit wrap where sequence 0 lands exactly on the 128 boundary (out_ack_seq = 0x3F80).
    assert(world_traffic_has_room(0x3FFF, 0x3F80));
    assert(!world_traffic_has_room(0, 0x3F80));
    assert(!world_traffic_has_room(1, 0x3F80));

    // 14-bit wrap where sequence 0 lands just inside the 128 boundary (out_ack_seq = 0x3F81).
    assert(world_traffic_has_room(0x3FFF, 0x3F81));
    assert(world_traffic_has_room(0, 0x3F81));
    assert(!world_traffic_has_room(1, 0x3F81));
    assert(!world_traffic_has_room(2, 0x3F81));

    // 14-bit wrap at base 0x3FFE for gap 2 and gap 129.
    assert(world_traffic_has_room(0, 0x3FFE));
    assert(!world_traffic_has_room(127, 0x3FFE));

    // Client acknowledgement ahead by 1 packet yields negative difference, leaving room.
    assert(world_traffic_has_room(50, 51));
    assert(world_traffic_has_room(0, 1));

    // Client acknowledgement ahead by 1 packet across the 14-bit wrap boundary (0x3FFF -> 0).
    assert(world_traffic_has_room(0x3FFF, 0));

    // Asymmetry at window boundary: ack ahead by 128 has room, but send ahead by 128 is closed.
    assert(world_traffic_has_room(100, 228));
    assert(!world_traffic_has_room(228, 100));

    // Client acknowledgement ahead by history size (256) and longest report (4096) leaves room.
    assert(world_traffic_has_room(1000, 1256));
    assert(world_traffic_has_room(500, 4596));

    // Directional asymmetry at maximum half-space offset (8191 ahead vs behind).
    assert(world_traffic_has_room(0, 8191));
    assert(!world_traffic_has_room(8191, 0));

    // Exact half-space tie (8192 apart) maps to -8192 in difference, leaving room in both directions.
    assert(world_traffic_has_room(0, 8192));
    assert(world_traffic_has_room(8192, 0));

    std::cout << "test_world_traffic_window_edges: ALL PASSED\n";
    return 0;
}
