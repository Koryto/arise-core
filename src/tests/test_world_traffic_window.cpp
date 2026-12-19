// The outgoing-burst window (src/net/connection/world_traffic_window.h):
// whether a connection has room, under its client's 256-packet ack-history
// window, for another native world tick's open.
#include "net/connection/world_traffic_window.h"

#include <cstdio>
#include <cstdlib>

using aoc::net::kWorldTrafficWindow;
using aoc::net::world_traffic_has_room;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

// Half of ReliableResend::kHistoryBits (256), the client's own ack-history
// size (reliable_resend.h:93-98).
static void the_window_is_half_the_clients_history() {
    CHECK(kWorldTrafficWindow == 128);
}

static void room_at_127_none_at_128() {
    CHECK(world_traffic_has_room(127, 0) == true);
    CHECK(world_traffic_has_room(128, 0) == false);
    CHECK(world_traffic_has_room(0, 0) == true);   // fully acknowledged
}

// The same 14-bit wrap ReliableResend::difference's own
// sequences_wrap_at_fourteen_bits (test_reliable_resend.cpp) exercises,
// reused here rather than reimplemented: a sequence 3 packets ahead across
// the 0x3FFF -> 0 boundary is well inside the window, 128 ahead across the
// same boundary is not, and 127 still is.
static void the_window_wraps_at_fourteen_bits() {
    CHECK(world_traffic_has_room(1, 0x3FFE) == true);       // 3 ahead, across the wrap
    CHECK(world_traffic_has_room(125, 0x3FFE) == true);     // 127 ahead, across the wrap
    CHECK(world_traffic_has_room(126, 0x3FFE) == false);    // 128 ahead, across the wrap
}

int main() {
    the_window_is_half_the_clients_history();
    room_at_127_none_at_128();
    the_window_wraps_at_fourteen_bits();
    if (failures) { std::printf("%d failure(s)\n", failures); return EXIT_FAILURE; }
    std::printf("ALL PASSED\n");
    return EXIT_SUCCESS;
}
