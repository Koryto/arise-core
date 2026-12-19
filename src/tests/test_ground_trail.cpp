// The player's grounded trail (world/ground_trail.h): where a player stood
// on the ground, cut wherever the walked ground does not join -- a jump onto
// a ledge or off one, a teleport, a floor that changed faster than anybody
// walks -- and the floor they stand on now, which a short jump keeps and a
// long fall, a mount or a cut does not (docs/creature-ai.md).
#undef NDEBUG
#include "world/ground_trail.h"

#include <cassert>
#include <cmath>
#include <cstdio>

using aoc::world::GroundTrail;
using aoc::world::GroundTrailRule;
using aoc::world::kPlayerStandingHeightCm;

namespace {

constexpr double kStand = kPlayerStandingHeightCm;   // 98: z over the floor

/// A walk in a straight line along x, a move every `step` cm, grounded,
/// `per_second` moves a second from `t0`.
double walk_x(GroundTrail& trail, const GroundTrailRule& rule, double from, double to, double y, double floor,
              double step, double t0, double per_second = 30) {
    double t = t0;
    for (double x = from; x <= to + 1e-9; x += step) {
        trail.observe(x, y, floor + kStand, true, t, rule);
        t += 1.0 / per_second;
    }
    return t;
}

bool contiguous(const GroundTrail& trail) {
    const auto& points = trail.points();
    for (size_t i = 1; i < points.size(); ++i)
        if (points[i].seq != points[i - 1].seq + 1) return false;
    return true;
}

}  // namespace

int main() {
    const GroundTrailRule rule;
    {
        // Moves 10 cm apart append a point every 50 cm, and the floor is the
        // move's z less a player's 98.
        GroundTrail trail;
        walk_x(trail, rule, 0, 1000, 0, 5000, 10, 0);
        const auto& points = trail.points();
        assert(points.size() == 21);
        for (size_t i = 0; i < points.size(); ++i) {
            assert(std::abs(points[i].x_cm - 50.0 * static_cast<double>(i)) < 1e-6);
            assert(points[i].floor_cm == 5000);
            assert(points[i].segment == points.front().segment);
        }
        assert(contiguous(trail));
        assert(trail.standing_floor_cm(1000, 0, 0.5, 1.5, 300) == 5000.0);
        std::printf("  [ok] walking appends every 50 cm, the floor is z - 98\n");
    }
    {
        // A floor rising 25 cm within the spacing appends early.
        GroundTrail trail;
        trail.observe(0, 0, 5000 + kStand, true, 0, rule);
        trail.observe(10, 0, 5025 + kStand, true, 0.03, rule);
        assert(trail.points().size() == 2 && trail.points().back().floor_cm == 5025);
        std::printf("  [ok] a 25 cm rise appends a point inside the spacing\n");
    }
    {
        // A jump in place: 0.6 s in the air (mode 3), landing on the floor it
        // left -- one segment, and the floor through the jump is the takeoff's.
        GroundTrail trail;
        double t = walk_x(trail, rule, 0, 200, 0, 5000, 10, 0);
        const auto segment = trail.points().back().segment;
        for (int i = 0; i < 18; ++i) {
            const double up = 150.0 * std::sin(3.14159265 * i / 18.0);
            trail.observe(200, 0, 5000 + kStand + up, false, t, rule);
            assert(trail.airborne());
            assert(trail.standing_floor_cm(200, 0, t, 1.5, 300) == 5000.0);
            t += 1.0 / 30;
        }
        walk_x(trail, rule, 200, 400, 0, 5000, 10, t);
        assert(!trail.airborne());
        for (const auto& point : trail.points()) assert(point.segment == segment);
        std::printf("  [ok] a jump in place keeps one segment and the takeoff floor\n");
    }
    {
        // Landing 120 cm higher (onto a ledge) starts a new segment; so does
        // landing 300 cm lower.
        for (const double landing : {120.0, -300.0}) {
            GroundTrail trail;
            double t = walk_x(trail, rule, 0, 200, 0, 5000, 10, 0);
            const auto before = trail.points().back().segment;
            trail.observe(230, 0, 5000 + kStand + 80, false, t, rule);
            trail.observe(260, 0, 5000 + kStand + 150, false, t + 0.2, rule);
            walk_x(trail, rule, 280, 400, 0, 5000 + landing, 10, t + 0.5);
            assert(trail.points().back().segment == before + 1);
            assert(trail.points().back().floor_cm == 5000 + landing);
        }
        std::printf("  [ok] landing 120 cm up or 300 cm down starts a new segment\n");
    }
    {
        // Grounded to grounded, no move in the air seen, the floor 300 cm
        // higher 50 cm on: nobody walks that, so it cuts.
        GroundTrail trail;
        const double t = walk_x(trail, rule, 0, 200, 0, 5000, 10, 0);
        const auto before = trail.points().back().segment;
        trail.observe(250, 0, 5300 + kStand, true, t, rule);
        assert(trail.points().back().segment == before + 1);
        // ... but a steep walked ramp, 20 cm up per 30 cm, does not.
        GroundTrail ramp;
        double z = 5000;
        for (double x = 0; x <= 600; x += 30, z += 20) ramp.observe(x, 0, z + kStand, true, x / 600, rule);
        for (const auto& point : ramp.points()) assert(point.segment == ramp.points().front().segment);
        std::printf("  [ok] an unwalkable floor change cuts even unseen; a walked ramp does not\n");
    }
    {
        // A 2000 cm flat jump between two grounded moves is a teleport: cut.
        GroundTrail trail;
        trail.observe(0, 0, 5000 + kStand, true, 0, rule);
        trail.observe(2000, 0, 5000 + kStand, true, 0.03, rule);
        assert(trail.points().size() == 2 && trail.points()[1].segment == trail.points()[0].segment + 1);
        std::printf("  [ok] a 20 m gap cuts\n");
    }
    {
        // cut(): the next point starts a new segment, and until a grounded
        // move the floor is not known.
        GroundTrail trail;
        const double t = walk_x(trail, rule, 0, 200, 0, 5000, 10, 0);
        trail.cut();
        assert(!trail.standing_floor_cm(200, 0, t, 1.5, 300));
        trail.observe(210, 0, 5000 + kStand, true, t, rule);
        assert(trail.points().back().segment == trail.points().front().segment + 1);
        assert(trail.standing_floor_cm(210, 0, t, 1.5, 300) == 5000.0);
        std::printf("  [ok] cut() starts a new segment and forgets the floor until a grounded move\n");
    }
    {
        // In the air past the grace: not known. A live position 400 cm from
        // the last grounded move (it moved some way the trail did not see,
        // a mount): not known.
        GroundTrail trail;
        const double t = walk_x(trail, rule, 0, 200, 0, 5000, 10, 0);
        trail.observe(220, 0, 5000 + kStand + 50, false, t, rule);
        assert(trail.standing_floor_cm(220, 0, t + 1.4, 1.5, 300) == 5000.0);
        assert(!trail.standing_floor_cm(220, 0, t + 1.6, 1.5, 300));
        GroundTrail ridden;
        const double u = walk_x(ridden, rule, 0, 200, 0, 5000, 10, 0);
        assert(ridden.standing_floor_cm(200 + 299, 0, u, 1.5, 300) == 5000.0);
        assert(!ridden.standing_floor_cm(200 + 400, 0, u, 1.5, 300));
        std::printf("  [ok] airborne past 1.5 s, or 4 m from the last grounded move, is not known\n");
    }
    {
        // The limit pops the oldest; seqs stay contiguous.
        GroundTrail trail;
        walk_x(trail, rule, 0, 50.0 * 600, 0, 5000, 50, 0);
        const auto& points = trail.points();
        assert(points.size() == rule.limit);
        assert(contiguous(trail));
        assert(points.back().seq == 600 && points.front().seq == 600 - (rule.limit - 1));
        std::printf("  [ok] 512 points kept, the oldest go, seqs contiguous\n");
    }
    {
        // Kraken's Belly (live, 2026-10-03): a player walking between its two
        // floors -- moves at z 5306 below and 5372 above, 66 cm apart, over a
        // walked ramp -- is one segment all the way.
        GroundTrail trail;
        double t = 0;
        double x = -1858240;
        for (int lap = 0; lap < 3; ++lap) {
            for (int i = 0; i < 40; ++i, x += 15, t += 0.033) trail.observe(x, 714370, 5306, true, t, rule);
            for (int i = 0; i <= 33; ++i, x += 15, t += 0.033) trail.observe(x, 714370, 5306 + 2.0 * i, true, t, rule);
            for (int i = 0; i < 40; ++i, x += 15, t += 0.033) trail.observe(x, 714370, 5372, true, t, rule);
            for (int i = 0; i <= 33; ++i, x += 15, t += 0.033) trail.observe(x, 714370, 5372 - 2.0 * i, true, t, rule);
        }
        for (const auto& point : trail.points()) assert(point.segment == trail.points().front().segment);
        std::printf("  [ok] Kraken's Belly's two floors over a walked ramp stay one segment\n");
    }
    std::printf("test_ground_trail: ok\n");
    return 0;
}
