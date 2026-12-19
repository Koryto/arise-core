// A wander's leg judged on the ground the walker walks (world/ambient_ground_check.h; #46, docs/creature-ambient-walk.md,
// "Generation"): with no navmesh the old rule (`ambient_path_clear` answered true) kept points behind walls, past ledges and up
// cliffs. Boxes and prisms written as test_creature_ground.cpp writes them, on a flat landscape.
//
// The walker's own stride (`AmbientGroundCheck::walk`, `ground_stride`, `Pace::of_walker`): 0ab127714's check took 50 cm
// strides and placed the feet at the first only (both gone since the server's check took the walker's rule), so a hole
// between two samples and a stride off a landscape face went unseen (cause (a) and (b) of the wanderers' stops, #46).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/collision_test_files.h"
#include "world/ambient_ground_check.h"
#include "world/creature_ground.h"
#include "world/nav_mesh.h"
#include "world/npc_walk.h"
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <chrono>
#include <string>
#include <system_error>
#include <vector>

using namespace aoc::world;

using aoc::test_files::at;
using aoc::test_files::box;
using aoc::test_files::profile_prism;
using aoc::test_files::ramp_height;
using aoc::test_files::TestMesh;
using aoc::test_files::TestTile;
using aoc::test_files::write_collision;
using aoc::test_files::write_flat_terrain;
using aoc::test_files::write_ramp;

namespace {

bool close(double value, double expected, double tolerance = 0.5) { return std::abs(value - expected) <= tolerance; }

int failures = 0;

/// A failed check says so and the test goes on: the cases below are read together.
void expect(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto dir = std::filesystem::temp_directory_path();
    const auto file = dir / "aoc-ambient-ground-check-test.bin";
    const auto terrain_file = dir / "aoc-ambient-ground-check-test-terrain.bin";
    const uint32_t solid = StructureCollision::kNavRelevant;
    // A wall 40 cm thick, 20 m long along y, 4 m tall at x 2000; a post 20 cm square at (5000, 0); a mesa 100 x 100 m and
    // 60 m tall at (35000, 0): a ledge all round its top; a steep ramp (56 deg, 3 m high) at (8000, 0). Two platforms 3 m
    // tall and 20 m wide with a 30 cm hole between them: the first ends at x 15060, the second begins at 15090. A wall 40 cm
    // thick, 20 m long and 4 m tall at x 25000 whose foot is 50 m over the landscape (z 5000 to 5400): a node town's structure,
    // on ground neither file holds a floor for.
    const std::vector<TestMesh> meshes = {box("wall", 50), box("post", 50), box("mesa", 50),
                                          profile_prism("ramp", {{-300, 0}, {-200, 0}, {0, 300}, {300, 300}})};
    const std::vector<TestTile> tiles = {
        {0, 0, {{0, solid, at(2000, 0, 200, 0.4f, 20, 4)},
                {1, solid, at(5000, 0, 100, 0.2f, 0.2f, 2)},
                {2, solid, at(35000, 0, 3000, 100, 100, 60)},
                {3, solid, at(8000, 0, 0)},
                {0, solid, at(14830, 0, 150, 4.6f, 20, 3)},
                {0, solid, at(15345, 0, 150, 5.1f, 20, 3)},
                {0, solid, at(25000, 0, 5200, 0.4f, 20, 4)}}},
    };
    write_collision(file, meshes, tiles);
    write_flat_terrain(terrain_file);
    const auto structures = StructureCollision::load(file);
    const auto terrain = TerrainHeights::load(terrain_file);
    assert(structures.problem().empty() && !structures.empty() && !terrain.empty());
    const WorldGround ground(&terrain, &structures);
    const NavMesh no_navmesh;   // no pack, as on every runtime
    assert(no_navmesh.empty());
    const AmbientGroundCheck check(no_navmesh, ground, true, true);
    const auto agent = creature_agent(40);
    const auto agent_kind = NavMesh::Agent::Default;
    using Feet = AmbientGroundCheck::Feet;
    using Spot = AmbientGroundCheck::Spot;
    using Pace = AmbientGroundCheck::Pace;
    // A leg walked as the walker walks it (`Pace::of_walker`: a Gravehide's 240 cm/s at a MoveSpeedMult of 1.05, the leg's
    // length at that speed and a second of slack for its time), arriving within 5 cm, the feet placed at every stride; the feet z
    // it ends on, nullopt when blocked.
    const auto leg = [&](const AmbientGroundCheck& c, double fx, double fy, double fz, double tx, double ty) -> std::optional<double> {
        const double total = std::hypot(tx - fx, ty - fy);
        const auto done = c.walk({fx, fy, fz}, {tx, ty}, agent, agent_kind, true, Pace::of_walker(240, 1.05, total / 240 + 1.0, 5.0));
        return done.end ? std::optional<double>(done.end->z) : std::nullopt;
    };

    {
        assert(step_got_nowhere(30, 0, true) && step_got_nowhere(30, 2.9, true));
        assert(!step_got_nowhere(30, 3.1, true) && !step_got_nowhere(30, 0, false) && !step_got_nowhere(0.5, 0, true));
        // A long ask is held to the 5 cm cap, not a tenth of it.
        assert(step_got_nowhere(300, 4.9, true) && !step_got_nowhere(300, 5.1, true));
        std::cout << "A step that got nowhere is the walker's own rule\n";
    }
    {
        // The empty navmesh and a wall between the points: the ground says no.
        assert(!leg(check, 0, 0, 0, 3000, 0));
        // The same side of the wall is open.
        assert(leg(check, 0, 0, 0, 1500, 0));
        std::cout << "A point behind a wall is refused with no navmesh\n";
    }
    {
        // Open floor arrives, with the end's feet z (flat landscape: 0).
        const auto end = leg(check, 0, 3000, 0, 1500, 3500);
        assert(end && close(*end, 0));
        // A leg already within the arrival distance arrives where it stands.
        assert(leg(check, 100, 100, 0, 102, 100));
        std::cout << "Open floor arrives with the feet z\n";
    }
    {
        // A ledge: the top of the mesa (z 6000) to 20 m past its edge.
        assert(!leg(check, 39000, 0, 6000, 41000, 0));
        assert(leg(check, 39000, 0, 6000, 37000, 0));
        std::cout << "A ledge refuses the point past it\n";
    }
    {
        // Too steep: a 56 degree face 3 m high is no way up.
        assert(!leg(check, 7000, 0, 0, 9000, 0));
        std::cout << "A too-steep face refuses the point up it\n";
    }
    {
        // A post 20 cm square on the way, the leg a little off its middle: the slide gets round it, as the walker does.
        const auto end = leg(check, 4000, 0, 0, 6000, 20);
        assert(end && close(*end, 0));
        // Dead on the post the walker's 15.75 cm stride finds no side to slide to and stands at it (the 50 cm stride the check
        // took before slid past it, a leg the walker could not walk; #46, R1).
        assert(!leg(check, 4000, 0, 0, 6000, 0));
        // Without the slide the same leg stops at the post.
        const AmbientGroundCheck straight(no_navmesh, ground, false, true);
        assert(!leg(straight, 4000, 0, 0, 6000, 20));
        std::cout << "A post the slide gets past arrives; without the slide it does not\n";
    }
    {
        // Collision off: the walker is not stepped on the ground, every leg arrives.
        const AmbientGroundCheck off(no_navmesh, ground, true, false);
        const auto end = leg(off, 0, 0, 12.0, 3000, 0);
        assert(end && close(*end, 12.0));
        std::cout << "Collision off arrives\n";
    }

    // The leg walked at a pace, the feet placed at every stride (the walker's way).
    const auto walked = [&](const AmbientGroundCheck& c, const Feet& from, const Spot& to, const Pace& pace) {
        return c.walk(from, to, agent, agent_kind, true, pace);
    };
    const auto distance = [](const AmbientGroundCheck::Walked& w, const Spot& to) {
        return std::hypot(w.end->x - to.x, w.end->y - to.y);
    };

    {
        // A stride is `step_creature` and what the walker makes of it (`ground_walker_step`: asked = the way to the goal, moved
        // = the way it got, stuck = `step_got_nowhere` of both and whether the straight way was stopped).
        double x = 1800, y = 0, feet = 0;
        std::optional<GroundFloor> hint;
        int strides = 0, stuck_at = -1;
        for (; strides < 40 && stuck_at < 0; ++strides) {
            const auto stride = ground_stride(ground, x, y, feet, x + 16, y, agent, true, true, hint ? &*hint : nullptr);
            const auto by_hand = step_creature(ground, x, y, feet, x + 16, y, agent, true, true, hint ? &*hint : nullptr);
            const double moved = std::hypot(by_hand.x - x, by_hand.y - y);
            expect(stride.step.known == by_hand.known && stride.step.x == by_hand.x && stride.step.y == by_hand.y &&
                      stride.step.feet_z == by_hand.feet_z && stride.step.obstructed == by_hand.obstructed,
                  "a stride is step_creature's step");
            expect(close(stride.asked, 16, 1e-9) && close(stride.moved, moved, 1e-9) &&
                      stride.stuck == step_got_nowhere(16, moved, by_hand.obstructed),
                  "a stride's asked, moved and stuck are the walker's");
            if (stride.stuck) stuck_at = strides;
            x = stride.step.x;
            y = stride.step.y;
            feet = stride.step.feet_z;
            hint = stride.step.floor;
        }
        expect(stuck_at > 0, "16 cm strides at the wall end stuck against it, stride " + std::to_string(stuck_at));
        expect(x < 1980, "and stand short of the wall's face, x " + std::to_string(x));
        // No floor within reach (off the heights file): nothing moves it, and it is not stuck.
        const auto off = ground_stride(ground, 60000, 0, 0, 60016, 0, agent, true, true, nullptr);
        expect(!off.step.known && !off.stuck && off.moved == 0 && close(off.asked, 16, 1e-9),
              "a stride with no floor in reach is unknown, never stuck");
        std::cout << "A stride is the walker's step: step_creature, asked, moved, stuck\n";
    }
    {
        // The walker's nominal stride and time budget, against the walker itself (`step_walk_path`): a Gravehide's 240 cm/s at
        // a MoveSpeedMult of 1.25, a leg of 480 cm and its second of slack.
        constexpr double kSpeed = 240, kScale = 1.25, kLength = 480, kArrival = 10;
        constexpr double kSeconds = kLength / kSpeed + 1.0;
        const auto pace = Pace::of_walker(kSpeed, kScale, kSeconds, kArrival);
        std::deque<WalkPoint> none;
        auto walk = start_walk(0, 0, 0, kLength, 0, kSpeed, kSeconds, kArrival, 0);
        walk.speed_scale = kScale;
        const auto first = step_walk_path(walk, none, kArrival, NpcWalk::kUpdatePeriod);
        expect(close(walk.x, pace.stride_cm, 1e-9) && !first.stopped,
              "one walker step covers the pace's stride, " + std::to_string(walk.x) + " vs " + std::to_string(pace.stride_cm));
        expect(close(pace.stride_cm, kSpeed * kScale * NpcWalk::kUpdatePeriod, 1e-9),
              "the stride is speed x scale x the update period");
        expect(pace.arrival_cm == kArrival, "the pace arrives where the plan says");
        int steps = 1;
        while (!walk.finished && steps < 1000) {
            step_walk_path(walk, none, kArrival, NpcWalk::kUpdatePeriod);
            ++steps;
        }
        expect(walk.finished && close(walk.x, kLength - kArrival, 1e-6) && steps <= static_cast<int>(pace.max_strides),
              "the walker arrives within the pace's strides, " + std::to_string(steps) + " of " +
                  std::to_string(pace.max_strides));
        // A walk that never gets there times out after exactly the strides the pace allows.
        auto far = start_walk(0, 0, 0, 1e6, 0, kSpeed, kSeconds, kArrival, 0);
        far.speed_scale = kScale;
        steps = 0;
        while (!far.finished && steps < 1000) {
            step_walk_path(far, none, kArrival, NpcWalk::kUpdatePeriod);
            ++steps;
        }
        expect(steps == static_cast<int>(pace.max_strides),
              "a walk that never arrives times out after the pace's strides, " + std::to_string(steps) + " vs " +
                  std::to_string(pace.max_strides));
        // No speed, or no scale: no stride and no strides.
        expect(Pace::of_walker(0, 1.05, 3, 10).stride_cm == 0 && Pace::of_walker(240, 0, 3, 10).max_strides == 0,
              "a walker that cannot move has no stride");
        std::cout << "The pace is the walker's stride and time budget\n";
    }
    {
        // A walker that covers no ground, or has no finite time to cover it in, is refused at once, not counted out. collision_probe's
        // `--legs` with stride 0 or speed 0 asked `leg / 0 + 1 s` = +inf of `of_walker` (a 0/0 NaN for a leg of no length), whose
        // `ceil(inf)` cast to a count is undefined and, with a stride of 0, walked ~2^63 strides that never neared the point.
        constexpr double kInf = std::numeric_limits<double>::infinity(), kNaN = std::numeric_limits<double>::quiet_NaN();
        const Feet start{0, 3000, 0};
        const Spot distant{3000, 3000};
        struct Case {
            const char* what;
            Pace pace;
        };
        const Case cases[] = {
            {"a stride of 0 and an infinite budget (collision_probe, stride 0)", Pace::of_walker(0, 1.0, kInf, 10)},
            {"a speed of 0 over a finite budget", Pace::of_walker(0, 1.0, 5.0, 10)},
            {"no scale over a finite budget", Pace::of_walker(240, 0, 5.0, 10)},
            {"a stride that walks, an infinite budget", Pace::of_walker(240, 1.0, kInf, 10)},
            {"a stride that walks, a budget that is not a number", Pace::of_walker(240, 1.0, kNaN, 10)},
            {"no speed and a budget that is not a number (0 / 0)", Pace::of_walker(0, 1.0, kNaN, 10)},
        };
        for (const Case& c : cases) {
            expect(c.pace.max_strides == 0, std::string(c.what) + " takes no strides, not " + std::to_string(c.pace.max_strides));
            // Only a count that would be a short walk is walked: on an unfixed pace the stride of 0 would not end.
            if (c.pace.max_strides > 1000) continue;
            const auto refused = walked(check, start, distant, c.pace);
            expect(!refused.end && refused.strides == 0 && refused.ended == AmbientGroundCheck::Walked::Ended::OutOfStrides,
                  std::string(c.what) + " is refused at once, strides " + std::to_string(refused.strides));
        }
        // A pace nobody filled in is such a walker too, not the removed 50 cm stride's dry run.
        const Pace none{};
        expect(none.stride_cm == 0 && none.max_strides == 0, "a default Pace has no stride and no strides");
        const auto stood = walked(check, start, distant, none);
        expect(!stood.end && stood.strides == 0 && stood.ended == AmbientGroundCheck::Walked::Ended::OutOfStrides,
              "a leg walked at a default Pace is refused at once");
        std::cout << "A walker that cannot move is refused at once\n";
    }
    {
        // A 30 cm hole 60-90 cm along a 200 cm leg, on a platform 3 m up: the walker's strides, 15.75 cm at 240 cm/s x 1.05, stand
        // in it (50 cm strides, the removed check's, would stand at 50 and 100 and never see it).
        const Feet on_platform{15000, 0, 300};
        const Spot across{15200, 0};
        const auto walker_pace = Pace::of_walker(240, 1.05, 200.0 / 240 + 1.0, 10);
        const auto refused = walked(check, on_platform, across, walker_pace);
        expect(!refused.end && refused.strides > 0 && refused.strides < walker_pace.max_strides,
              "a walk at the walker's stride is refused at the hole, strides " + std::to_string(refused.strides));
        expect(!walked(check, on_platform, across, Pace{16, 10, 40}).end, "and at 16 cm");
        // The platform before the hole is open.
        const auto before = walked(check, on_platform, Spot{15050, 0}, Pace{16, 10, 40});
        expect(before.end && close(before.end->z, 300) && distance(before, Spot{15050, 0}) <= 10,
              "a leg that ends before the hole arrives at the walker's stride");
        std::cout << "A hole between two 50 cm samples is refused at the walker's stride\n";
    }
    {
        // The end spot: within the plan's arrival of the point, at the floor's feet z; the strides taken and the strides allowed.
        const Feet start{0, 3000, 0};
        const Spot point{300, 3000};
        const auto arrives = walked(check, start, point, Pace{16, 10, 40});
        expect(arrives.end && distance(arrives, point) <= 10 && close(arrives.end->z, 0),
              "a walk ends within the plan's arrival");
        expect(arrives.strides == 19, "300 cm at 16 cm a stride is 19 strides, got " + std::to_string(arrives.strides));
        // Fewer strides than the leg needs: the walker's time is up, the leg refused.
        const auto late = walked(check, start, point, Pace{16, 10, 18});
        expect(!late.end && late.strides == 18, "a walk that runs out of strides is refused after them");
        // A leg that is there already arrives where it stands, in no strides.
        const auto there = walked(check, Feet{100, 100, 0}, Spot{104, 100}, Pace{16, 10, 5});
        expect(there.end && there.strides == 0 && close(there.end->x, 100), "a leg within the arrival takes no stride");
        // Collision off: every leg arrives, at its point.
        const AmbientGroundCheck off(no_navmesh, ground, true, false);
        const auto free = walked(off, Feet{0, 0, 12}, Spot{3000, 0}, Pace{16, 10, 3});
        expect(free.end && close(free.end->x, 3000) && close(free.end->z, 12), "collision off arrives at the point");
        std::cout << "A walk ends within the plan's arrival and counts its strides\n";
    }
    {
        // A leg a wall stopped, and the check of the next leg from the spot it stopped on (#46, R3: a route built again starts its first
        // check where the creature stands). The walker's own step kept the creature outside the wall (`ground_stride`), and `Walked::at`
        // is that exact spot, so a leg away from the wall passes from it: the start needs no nudge. (P1 refused one arrival at stride 1
        // because it started at the log's cm-rounded stop spot, which can lie inside the wall's tolerance; the server's `standing` is
        // the creature's real position, not a logged one.)
        const auto pace = Pace::of_walker(240, 1.05, 600.0 / 240 + 1.0, 10);
        const auto into = walked(check, Feet{1700, 0, 0}, Spot{2300, 0}, pace);
        expect(!into.end && into.ended == AmbientGroundCheck::Walked::Ended::Stuck && into.stop != GroundStep::Stop::None,
              "a leg into the wall is stopped by it");
        expect(into.at.x > 1900 && into.at.x < 1980, "and stops short of the wall's face, x " + std::to_string(into.at.x));
        const Feet stopped = into.at;
        for (const Spot& away : {Spot{stopped.x - 300, stopped.y}, Spot{stopped.x - 250, stopped.y + 250},
                                 Spot{stopped.x - 250, stopped.y - 250}, Spot{stopped.x - 40, stopped.y}}) {
            const auto out = walked(check, stopped, away, pace);
            expect(out.end.has_value() && distance(out, away) <= 10,
                  "a leg away from the wall passes from the exact spot the stop left, to (" + std::to_string(away.x) + ", " +
                      std::to_string(away.y) + ") after " + std::to_string(out.strides) + " strides");
        }
        // The same spot, the wall still ahead: refused again, so the pass above is the leg's, not the spot's.
        expect(!walked(check, stopped, Spot{2300, 0}, pace).end, "a leg into the wall from there is refused again");
        std::cout << "A leg away from the wall passes from the spot a wall stopped the last one on\n";
    }
    {
        // No floor in reach, with no structure either: the walker walks it the old way, on the landscape's heights (here none:
        // the walk's height stays), stride by stride (`old_way_stride`), and the leg arrives as any other.
        const auto adrift = walked(check, Feet{60000, 0, 7}, Spot{60200, 0}, Pace{16, 10, 40});
        expect(adrift.end && distance(adrift, Spot{60200, 0}) <= 10 && close(adrift.end->z, 7) && adrift.strides == 12 &&
                  adrift.ended == AmbientGroundCheck::Walked::Ended::Arrived,
              "a leg over ground with no floor arrives by the old way, stride by stride, strides " + std::to_string(adrift.strides));
        std::cout << "No floor at the start leaves the leg to the walker's old way\n";
    }
    {
        // Ground neither file holds, with a structure across the leg (#46: an `on_node_platform` wanderer stands on its town's own
        // landscape; a drawn point lies past a structure the files hold). Nothing is a step from the feet at z 5000, so every stride
        // is the walker's old way, and the walker is stopped by the wall (z 5000 to 5400) at x 25000: so is the dry run. It answered
        // clear for the whole leg from its first stride before.
        const Feet in_town{24000, 0, 5000};
        const auto pace = Pace::of_walker(240, 1.05, 2000.0 / 240 + 1.0, 10);
        const auto into = check.walk(in_town, Spot{26000, 0}, agent, agent_kind, false, pace);
        expect(!into.end && into.ended == AmbientGroundCheck::Walked::Ended::Stuck && into.stop == GroundStep::Stop::Wall &&
                  into.mesh == 0,
              "a leg across a structure over ground with no floor is refused, stopped as against a wall");
        expect(into.strides > 20 && into.at.x > 24800 && into.at.x < 25000 && close(into.at.z, 5000),
              "after walking the ground up to it, strides " + std::to_string(into.strides) + ", x " + std::to_string(into.at.x));
        // The same ground, the wall not in the way: the leg arrives, over the old way's heights (the feet's stay).
        const auto away = check.walk(in_town, Spot{23000, 0}, agent, agent_kind, false, pace);
        expect(away.end && distance(away, Spot{23000, 0}) <= 10 && close(away.end->z, 5000) && away.strides > 50,
              "and the leg away from it arrives, strides " + std::to_string(away.strides));
        // A creature that is placed on a floor meets the same wall the same way: no floor within reach of its feet either.
        const auto placed = check.walk(in_town, Spot{26000, 0}, agent, agent_kind, true, pace);
        expect(!placed.end && placed.ended == AmbientGroundCheck::Walked::Ended::Stuck && close(placed.at.x, into.at.x, 1e-9),
              "with `place` on the same ground and wall are refused at the same spot");
        std::cout << "A leg over ground with no floor is refused at a structure across it\n";
    }
    {
        // The landscape ends at x 50000: a leg that walks off it is refused at the stride that meets the edge, stuck on a ledge (the
        // ground gives no way on), as the walker is stopped there: the strides before it stand on a floor and the one past has none
        // a step down. It is not cleared as a leg over no floor at all.
        const auto edge = walked(check, Feet{49900, 0, 0}, Spot{50300, 0}, Pace{16, 10, 60});
        expect(!edge.end && edge.strides > 1 && edge.strides < 60 && edge.at.x < 50000,
              "a leg that walks off the landscape is refused, strides " + std::to_string(edge.strides));
        expect(edge.ended == AmbientGroundCheck::Walked::Ended::Stuck && edge.stop == GroundStep::Stop::Ledge,
              "and it ended stuck on a ledge, not out of strides or clear");
        std::cout << "A leg off the landscape's edge is refused\n";
    }
    {
        // A landscape face mid-leg (test_landscape_slope.cpp, `stranded_on_a_wide_face`): a creature left on a 70 degree face
        // walks down it to its point. The feet are placed at every stride, as the walker places them, and the leg walks on.
        constexpr double kLong = 3000.0, kSlope = 70.0;
        const auto ramp_file = write_ramp("aoc_ambient_ground_check_wide_face.bin", kSlope, kLong);
        const auto ramp = TerrainHeights::load(ramp_file);
        expect(ramp.problem().empty() && !ramp.empty(), "the wide cliff file loads");
        const WorldGround face_ground(&ramp, nullptr);
        const AmbientGroundCheck face_check(no_navmesh, face_ground, true, true);
        const auto face_agent = creature_agent(35);
        const Feet on_face{1500, 0, ramp_height(1500, kSlope, kLong)};
        const Spot down{1200, 0};
        const auto walker_pace = Pace::of_walker(240, 1.05, 300.0 / 240 + 1.0, 10);
        const auto walk_on = face_check.walk(on_face, down, face_agent, agent_kind, true, walker_pace);
        expect(walk_on.end.has_value(), "the walker's stride walks on down the face");
        if (walk_on.end) {
            expect(distance(walk_on, down) <= 10.0, "to within the arrival of its point, x " + std::to_string(walk_on.end->x));
            expect(std::abs(walk_on.end->z - ramp_height(walk_on.end->x, kSlope, kLong)) < 5.0,
                  "standing on the face at the end, z " + std::to_string(walk_on.end->z));
            expect(walk_on.strides >= 18, "after the 300 cm in 16 cm strides, " + std::to_string(walk_on.strides));
        }
        // Up the same face the leg is refused, as the walker is stopped there.
        const auto up = face_check.walk(on_face, Spot{1800, 0}, face_agent, agent_kind, true, walker_pace);
        expect(!up.end, "a leg up the face is refused");
        // The node town's creature (`place` off) with no floor under it is not placed: it walks the old way, its feet following the
        // landscape's heights down the face stride by stride (`old_way_stride`), to the point.
        const auto town = face_check.walk(on_face, down, face_agent, agent_kind, false, walker_pace);
        expect(town.end && distance(town, down) <= 10.0 && town.strides >= 18 &&
                  std::abs(town.end->z - ramp_height(town.end->x, kSlope, kLong)) < 5.0,
              "with place off a stride that finds no floor is the walker's old way down the face, strides " +
                  std::to_string(town.strides));
        std::error_code gone;
        std::filesystem::remove(ramp_file, gone);
        std::cout << "A landscape face mid-leg: the walker's stride walks on down it and is refused up it\n";
    }

    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    std::filesystem::remove(terrain_file, ignored);
    {
        // The cost of an open burst (the Aelan crowd opening at once, #46): each creature's generator asks up to 6 points x 20
        // tries a leg of 0.3-0.6 x 600 cm = 180-360 cm. Worst case here: 100 creatures, all 120 legs checked, 360 cm each,
        // in the walls' and the post's neighbourhood and in the open. This is a synthetic ground (a handful of boxes), not
        // the real world's: the number is printed, and the bound is loose on purpose (a pass budget is 50 ms). At the walker's
        // stride (15.75 cm: a Gravehide's 240 cm/s x 1.05).
        constexpr int kCreatures = 100, kChecks = 120;
        int walker_clear = 0;
        const auto pace = Pace::of_walker(240, 1.05, 360.0 / 240 + 1.0, 10);
        const auto walker_begin = std::chrono::steady_clock::now();
        for (int c = 0; c < kCreatures; ++c) {
            const double base_x = 1000.0 + 60.0 * c;   // 1000..6940: the wall at 2000, the post at 5000 inside
            for (int k = 0; k < kChecks; ++k) {
                const double angle = 0.05 * k;
                const double y = 200.0 * (k % 5);
                if (walked(check, {base_x, y, 0}, {base_x + 360.0 * std::cos(angle), y + 360.0 * std::sin(angle)}, pace).end)
                    ++walker_clear;
            }
        }
        const double walker_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - walker_begin).count();
        std::cout << "Open burst at the walker's stride: " << kCreatures * kChecks << " checks (" << walker_clear << " clear) in "
                  << walker_ms << " ms, " << 1000.0 * walker_ms / (kCreatures * kChecks) << " us a check" << std::endl;
        assert(walker_ms < 4000.0);
    }
    if (failures) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << "All ambient ground check tests passed\n";
    return 0;
}
