// A lift's cycle (world/elevator_catalog.h `elevator_state_at`), as
// BP_Dunz_Elevator_Shaft's bytecode runs it on the server: 5 s at the bottom
// with the bottom gate open, 10 s rising with both shut (MoveState 1), 5 s at
// the top with the top gate open, 10 s falling (MoveState 2) -- the platform's
// relative height TimelineDown's linear track times ElevatorTop.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/elevator_catalog.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::world::elevator_state_at;
using aoc::world::ElevatorSegment;
using aoc::world::ElevatorShaft;
using aoc::world::ElevatorState;

bool near(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

void expect(const ElevatorState& s, ElevatorSegment segment, int move_state, bool top, bool bottom, double z,
            const char* when) {
    if (s.segment != segment || s.move_state != move_state || s.top_gate_open != top || s.bottom_gate_open != bottom ||
        !near(s.platform_z_cm, z, 1e-6)) {
        std::fprintf(stderr, "at %s: %s, MoveState %d, top %d, bottom %d, z %.6f\n", when,
                     aoc::world::elevator_segment_name(s.segment), s.move_state, s.top_gate_open, s.bottom_gate_open,
                     s.platform_z_cm);
        std::abort();
    }
}

}  // namespace

int main() {
    const ElevatorShaft shaft;   // the class default: top 5450, pause 5, ride 10
    CHECK(near(shaft.cycle_s(), 30), "the cycle is not 30 s");

    {
        // The plan's sample points.
        expect(elevator_state_at(shaft, 0), ElevatorSegment::AtBottom, 0, false, true, 0, "0 s");
        expect(elevator_state_at(shaft, 4.99), ElevatorSegment::AtBottom, 0, false, true, 0, "4.99 s");
        expect(elevator_state_at(shaft, 5), ElevatorSegment::Rising, 1, false, false, 0, "5 s");
        expect(elevator_state_at(shaft, 10), ElevatorSegment::Rising, 1, false, false, 2725, "10 s");
        expect(elevator_state_at(shaft, 15), ElevatorSegment::AtTop, 0, true, false, 5450, "15 s");
        expect(elevator_state_at(shaft, 17.5), ElevatorSegment::AtTop, 0, true, false, 5450, "17.5 s");
        expect(elevator_state_at(shaft, 20), ElevatorSegment::Falling, 2, false, false, 5450, "20 s");
        expect(elevator_state_at(shaft, 25), ElevatorSegment::Falling, 2, false, false, 2725, "25 s");
        expect(elevator_state_at(shaft, 29.9), ElevatorSegment::Falling, 2, false, false, 54.5, "29.9 s");
        CHECK(near(elevator_state_at(shaft, 29.9).platform_z_cm, 54.5, 1e-6), "29.9 s is not 54.5 cm up");
        std::printf("  [ok] 0, 5, 10, 15, 17.5, 25 and 29.9 s\n");
    }

    {
        // The cycle repeats, either side of the clock's start, and says how
        // far the next edge is.
        expect(elevator_state_at(shaft, 30), ElevatorSegment::AtBottom, 0, false, true, 0, "30 s");
        expect(elevator_state_at(shaft, 3 * 30 + 10), ElevatorSegment::Rising, 1, false, false, 2725, "100 s");
        expect(elevator_state_at(shaft, -5), ElevatorSegment::Falling, 2, false, false, 2725, "-5 s");
        CHECK(near(elevator_state_at(shaft, 12).next_edge_s, 3), "12 s is not 3 s from the top");
        CHECK(near(elevator_state_at(shaft, 27).next_edge_s, 3), "27 s is not 3 s from the bottom");
        CHECK(near(elevator_state_at(shaft, 31).phase_s, 1), "31 s is not 1 s into the cycle");
        std::printf("  [ok] the cycle repeats, and says how far its next edge is\n");
    }

    {
        // The platform's height is continuous across every edge, and the
        // three variables change exactly four times a cycle -- the four
        // bunches the server sends reliably.
        double last_z = 0;
        ElevatorState last = elevator_state_at(shaft, 0);
        int changes = 0;
        for (int step = 1; step <= 30000; ++step) {
            const auto now = elevator_state_at(shaft, step * 0.001);
            CHECK(std::abs(now.platform_z_cm - last_z) <= 545 * 0.001 + 1e-6, "the platform jumps");
            changes += !now.same_variables(last);
            last_z = now.platform_z_cm;
            last = now;
        }
        CHECK(changes == 4, "the variables do not change exactly four times a cycle");
        std::printf("  [ok] the platform moves at 545 cm/s and never jumps; four changes a cycle\n");
    }

    {
        // StartAtTop starts at the top, ready to go down; the Honorsworn
        // lift's own top is 2200.
        ElevatorShaft top = shaft;
        top.start_at_top = true;
        expect(elevator_state_at(top, 0), ElevatorSegment::AtTop, 0, true, false, 5450, "StartAtTop 0 s");
        expect(elevator_state_at(top, 5), ElevatorSegment::Falling, 2, false, false, 5450, "StartAtTop 5 s");
        ElevatorShaft tower = shaft;
        tower.top_cm = 2200;
        expect(elevator_state_at(tower, 10), ElevatorSegment::Rising, 1, false, false, 1100, "Honorsworn 10 s");
        ElevatorShaft slow = shaft;
        slow.pause_s = 0;
        expect(elevator_state_at(slow, 0), ElevatorSegment::Rising, 1, false, false, 0, "no pause 0 s");
        std::printf("  [ok] StartAtTop, another top, no pause\n");
    }

    {
        // Nothing that is no time is a time.
        expect(elevator_state_at(shaft, std::nan("")), ElevatorSegment::AtBottom, 0, false, true, 0, "NaN");
        ElevatorShaft broken = shaft;
        broken.ride_s = 0;
        broken.pause_s = 0;
        expect(elevator_state_at(broken, 3), ElevatorSegment::AtBottom, 0, false, true, 0, "a zero cycle");
    }

    std::printf("test_elevator_clock: all passed\n");
    return 0;
}
