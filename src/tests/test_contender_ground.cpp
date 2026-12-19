// What a creature can tell of the floor under a player, and whether it may
// notice them (world/contender_ground.h; docs/creature-ai.md): a rider is on
// a floor while the mount's own moves walk -- or for a jump's grace while it
// falls -- wherever the heights file has no ground under them, so creatures
// notice a rider as retail's do (Discord bug #16, "No aggro while riding a
// mount"); a mount flying, swimming or long falling is still passed over.
// Walkers are judged as before. The numbers are retail's own: capture
// metalworking_construction_crates_de43a7, an L23 player on a ground mount.
#undef NDEBUG
#include "world/contender_ground.h"
#include "world/npc_perception.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

using aoc::world::Contender;
using aoc::world::ContenderGround;
using aoc::world::ContenderGroundRule;
using aoc::world::contender_ground;
using aoc::world::GroundTrail;
using aoc::world::GroundTrailRule;
using aoc::world::kPlayerStandingHeightCm;
using aoc::world::MountFooting;
using aoc::world::NpcIntelligence;
using aoc::world::NpcPose;
using aoc::world::NpcSense;
using aoc::world::perceives_unprovoked;

namespace {

constexpr double kStand = kPlayerStandingHeightCm;   // 98: z over the floor

struct At {
    double x, y, z;
};

/// A Slate Wolf (Wolf_C) as the class data has it: NPCPawn's sight (2000 cm,
/// 45 deg, 650 vertical) and the wolf's own hearing (2000 cm, 425 vertical),
/// at its level's full 2000 cm radius.
NpcIntelligence slate_wolf() {
    NpcIntelligence wolf;
    wolf.read = true;
    wolf.aggro_radius_cm = 2000;
    wolf.sight_enabled = true;
    wolf.sight_radius_cm = 2000;
    wolf.sight_cone_deg = 45;
    wolf.sight_vertical_cm = 650;
    wolf.hearing_enabled = true;
    wolf.hearing_radius_cm = 2000;
    wolf.hearing_vertical_cm = 425;
    return wolf;
}

/// The player walked up on foot and then got on: two grounded moves, and
/// the cut `ride_mount` makes (and every packet while ridden repeats).
GroundTrail ridden_up(const At& at) {
    GroundTrail trail;
    const GroundTrailRule rule;
    trail.observe(at.x - 100, at.y, at.z, true, 0.0, rule);
    trail.observe(at.x, at.y, at.z, true, 0.1, rule);
    trail.cut();
    return trail;
}

/// The same player, still on foot.
GroundTrail walked_up(const At& at) {
    GroundTrail trail;
    const GroundTrailRule rule;
    trail.observe(at.x - 100, at.y, at.z, true, 0.0, rule);
    trail.observe(at.x, at.y, at.z, true, 0.1, rule);
    return trail;
}

/// A mount whose moves walk, the newest at `z` at time `t`.
MountFooting walking(double z, double t = 0.1) {
    MountFooting footing;
    footing.observe(1, z, t);
    return footing;
}

NpcSense notice(const At& at, const ContenderGround& ground, const NpcPose& npc) {
    Contender who;
    who.key = "rider";
    who.x_cm = at.x;
    who.y_cm = at.y;
    who.z_cm = at.z;
    who.floor_cm = ground.floor_cm;
    who.floor_grounded = ground.grounded;
    who.mounted = ground.mounted;
    who.unnoticeable = ground.unnoticeable;
    return perceives_unprovoked(slate_wolf(), 2000, npc, who);
}

ContenderGroundRule develop_rule() {
    ContenderGroundRule rule;
    rule.rider_by_movement_mode = false;
    return rule;
}

/// A wiring check that says which line went missing, under any build type.
void require(bool ok, const std::string& what) {
    if (ok) return;
    std::fprintf(stderr, "test_contender_ground: FAILED: %s\n", what.c_str());
    std::exit(1);
}

std::string read_source(const char* relative) {
    std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / relative, std::ios::binary);
    require(static_cast<bool>(input), std::string("source missing: ") + relative);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

/// The text from `first` up to `last`: where a call is meant to stand.
std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    require(begin != std::string_view::npos, "not in the source: " + std::string(first));
    const auto end = source.find(last, begin);
    require(end != std::string_view::npos, "not in the source after it: " + std::string(last));
    return source.substr(begin, end - begin);
}

bool has(std::string_view text, std::string_view needle) { return text.find(needle) != std::string_view::npos; }

size_t count(std::string_view text, std::string_view needle) {
    size_t n = 0;
    for (auto at = text.find(needle); at != std::string_view::npos; at = text.find(needle, at + needle.size())) ++n;
    return n;
}

}  // namespace

int main() {
    const ContenderGroundRule rule;
    {
        // The packed movement mode: 1 Walking and 2 NavWalking are on a
        // floor, bit 3 (a NavWalking ground mode) changes nothing; 3 Falling,
        // 4 Swimming, 5 Flying, 6 Custom and anything at or over 16 (a custom
        // mode) are not.
        using aoc::world::falling_movement_mode;
        using aoc::world::grounded_movement_mode;
        assert(grounded_movement_mode(1) && grounded_movement_mode(2));
        assert(grounded_movement_mode(9) && grounded_movement_mode(10));
        for (const uint8_t mode : {0, 3, 4, 5, 6, 11, 13, 16, 17, 129, 255}) assert(!grounded_movement_mode(mode));
        assert(falling_movement_mode(3) && falling_movement_mode(11));
        assert(!falling_movement_mode(1) && !falling_movement_mode(5) && !falling_movement_mode(19));
        std::printf("  [ok] Walking and NavWalking are on a floor, the ground-mode bit aside\n");
    }
    {
        // Retail t=222.7 (pkt 13097): the L23 player rides at a walk (mount
        // channel, mode 1) and a Slate Wolf 11 m off turns on them, heard.
        // On a server with no heights file -- the test server's CI bundle
        // carries no terrain/ -- the rider was "in the air" and never noticed.
        const At rider{-1192837.9, -550510.3, 10111.7};
        const NpcPose wolf{-1193669.3, -551225.6, 10062.1, 286.9};
        const auto trail = ridden_up(rider);
        const auto footing = walking(rider.z);

        const auto mounted = contender_ground(rider.x, rider.y, rider.z, std::nullopt, trail, 0.2, &footing, rule);
        assert(mounted.mounted && mounted.grounded && !mounted.unnoticeable);
        assert(mounted.floor_cm && std::abs(*mounted.floor_cm - (rider.z - kStand)) < 1e-9);
        assert(notice(rider, mounted, wolf) == NpcSense::Heard);

        // The same player on foot is heard as well: the trail stands them.
        const auto on_foot = walked_up(rider);
        const auto walker = contender_ground(rider.x, rider.y, rider.z, std::nullopt, on_foot, 0.2, nullptr, rule);
        assert(!walker.mounted && walker.grounded && notice(rider, walker, wolf) == NpcSense::Heard);

        // develop's rule: not noticed at all.
        const auto before =
            contender_ground(rider.x, rider.y, rider.z, std::nullopt, trail, 0.2, &footing, develop_rule());
        assert(before.mounted && !before.grounded && before.unnoticeable);
        assert(notice(rider, before, wolf) == NpcSense::None);

        // With the heights file, on the landscape: grounded by the ground
        // itself, under either rule.
        const double landscape = rider.z - kStand - 30;
        for (const auto& which : {rule, develop_rule()}) {
            const auto ground = contender_ground(rider.x, rider.y, rider.z, landscape, trail, 0.2, &footing, which);
            assert(ground.grounded && !ground.unnoticeable && ground.floor_cm == landscape);
            assert(notice(rider, ground, wolf) == NpcSense::Heard);
        }
        std::printf("  [ok] retail's Slate Wolf hears a walking rider with no heights file (develop: nobody)\n");
    }
    {
        // Retail t=200.3: the same ride on SM_DunzBridgeKit_05, 3279 cm over
        // the landscape. With the heights file read, develop's rider was 32 m
        // "off the ground" and nothing on the bridge noticed them; a creature
        // 8 m ahead facing them sees them now.
        const At rider{-1176789.6, -557212.2, 10945.9};
        const NpcPose creature{-1176789.6, -556412.2, 10945.9, 270.0};
        const double landscape = rider.z - kStand - 3279;
        const auto trail = ridden_up(rider);
        const auto footing = walking(rider.z);
        const auto bridge = contender_ground(rider.x, rider.y, rider.z, landscape, trail, 0.2, &footing, rule);
        assert(bridge.mounted && bridge.grounded && !bridge.unnoticeable);
        assert(*bridge.floor_cm == rider.z - kStand);
        assert(notice(rider, bridge, creature) == NpcSense::Seen);
        const auto before = contender_ground(rider.x, rider.y, rider.z, landscape, trail, 0.2, &footing, develop_rule());
        assert(before.unnoticeable && notice(rider, before, creature) == NpcSense::None);
        std::printf("  [ok] a rider on a bridge 33 m over the landscape is seen (develop: nobody)\n");
    }
    {
        // A gryphon in flight (mode 5) is still passed over: 10 m up with
        // no heights, or with the landscape 10 m below. Swimming (4) and a
        // custom mode the same. Within `mounted_band_cm` of the landscape
        // the ground itself still stands it, as before.
        const At rider{0, 0, 20000};
        const auto trail = ridden_up(rider);
        for (const uint8_t mode : {5, 4, 6, 20}) {
            MountFooting footing = walking(rider.z - 1000, 0.0);
            footing.observe(mode, rider.z, 0.5);
            assert(!footing.grounded(0.5, 1.5));
            for (const auto& landscape : {std::optional<double>{}, std::optional<double>{rider.z - kStand - 1000}}) {
                const auto flying = contender_ground(rider.x, rider.y, rider.z, landscape, trail, 0.6, &footing, rule);
                assert(flying.mounted && !flying.grounded && flying.unnoticeable);
                assert(*flying.floor_cm == rider.z - kStand);
            }
            const auto low = contender_ground(rider.x, rider.y, rider.z, rider.z - kStand - 200, trail, 0.6, &footing,
                                              rule);
            assert(low.grounded && !low.unnoticeable);
        }
        std::printf("  [ok] a mount flying, swimming or in a custom mode is not noticed\n");
    }
    {
        // A mount's jump keeps the floor it left for the grace (1.5 s), as a
        // walker's does; a longer fall is in the air. The floor through the
        // jump is the takeoff's, not the rider's z in the air.
        const At ground_at{500, 500, 8000};
        const auto trail = ridden_up(ground_at);
        MountFooting footing = walking(ground_at.z, 10.0);
        footing.observe(3, ground_at.z + 120, 10.1);
        assert(footing.airborne_since_s == 10.1);
        footing.observe(3, ground_at.z + 160, 10.4);   // still the same jump
        assert(footing.airborne_since_s == 10.1);
        const double up = ground_at.z + 160;
        const auto jump = contender_ground(ground_at.x, ground_at.y, up, std::nullopt, trail, 11.1, &footing, rule);
        assert(jump.grounded && !jump.unnoticeable && *jump.floor_cm == ground_at.z - kStand);
        const auto fall = contender_ground(ground_at.x, ground_at.y, up, std::nullopt, trail, 12.1, &footing, rule);
        assert(!fall.grounded && fall.unnoticeable && *fall.floor_cm == up - kStand);
        // Landed: on a floor again, at once.
        footing.observe(1, ground_at.z - 40, 12.2);
        assert(!footing.airborne_since_s);
        const auto landed =
            contender_ground(ground_at.x, ground_at.y, ground_at.z - 40, std::nullopt, trail, 12.3, &footing, rule);
        assert(landed.grounded && *landed.floor_cm == ground_at.z - 40 - kStand);
        // A jump straight off the mount-up, before any move came: the rider's
        // own z stands for the floor.
        MountFooting fresh;
        fresh.observe(3, 9000, 1.0);
        const auto early = contender_ground(0, 0, 9000, std::nullopt, trail, 1.5, &fresh, rule);
        assert(early.grounded && *early.floor_cm == 9000 - kStand);
        // However far the jump goes flat in the grace -- 20 m, a sprinting
        // mount off a ledge -- it keeps the floor it left, as a walker's
        // jump does: the trail asks `standing_match_cm` only of a grounded
        // head, never of one in the air.
        MountFooting sprint = walking(ground_at.z, 20.0);
        sprint.observe(3, ground_at.z - 300, 20.1);
        const auto far =
            contender_ground(ground_at.x + 2000, ground_at.y, ground_at.z - 300, std::nullopt, trail, 21.4, &sprint, rule);
        assert(far.grounded && *far.floor_cm == ground_at.z - kStand);
        GroundTrail walker = walked_up(ground_at);
        walker.observe(ground_at.x + 2000, ground_at.y, ground_at.z - 300, false, 0.2, GroundTrailRule{});
        const auto walker_far = contender_ground(ground_at.x + 2000, ground_at.y, ground_at.z - 300, std::nullopt,
                                                 walker, 1.5, nullptr, rule);
        assert(walker_far.grounded && *walker_far.floor_cm == ground_at.z - kStand);
        std::printf("  [ok] a mount's jump keeps its floor for 1.5 s, however far, as a walker's; a longer fall does not\n");
    }
    {
        // A ride starts on the ground (`ride_mount` stands the footing on it
        // before the first move comes), and a mount that stands still sends
        // nothing: still walking.
        const MountFooting summoned;
        assert(summoned.movement_mode == 1 && !summoned.airborne_since_s && !summoned.floor_cm);
        assert(summoned.grounded(1000.0, 1.5));
        const At rider{0, 0, 3000};
        const auto trail = ridden_up(rider);
        const auto standing = contender_ground(rider.x, rider.y, rider.z, std::nullopt, trail, 1000.0, &summoned, rule);
        assert(standing.mounted && standing.grounded && *standing.floor_cm == rider.z - kStand);
        std::printf("  [ok] a mount just ridden, or standing still, is on the ground\n");
    }
    {
        // Walkers are judged exactly as before, under either rule.
        const At at{100, 200, 5000 + kStand};
        for (const auto& which : {rule, develop_rule()}) {
            // On the landscape: its ground.
            const GroundTrail empty;
            const auto on_land = contender_ground(at.x, at.y, at.z, 5000.0, empty, 0, nullptr, which);
            assert(on_land.grounded && !on_land.mounted && *on_land.floor_cm == 5000);
            // Off it, by the trail.
            const auto trail = walked_up(at);
            const auto by_trail = contender_ground(at.x, at.y, at.z, std::nullopt, trail, 0.5, nullptr, which);
            assert(by_trail.grounded && *by_trail.floor_cm == 5000);
            // Never seen to move: their z less 98, grounded.
            const auto fresh = contender_ground(at.x, at.y, at.z, std::nullopt, empty, 0, nullptr, which);
            assert(fresh.grounded && !fresh.unnoticeable && *fresh.floor_cm == 5000);
            // After a cut (a dismount, a teleport) until a grounded move: not.
            GroundTrail cut = walked_up(at);
            cut.cut();
            const auto after_cut = contender_ground(at.x, at.y, at.z, std::nullopt, cut, 0.5, nullptr, which);
            assert(!after_cut.grounded && after_cut.unnoticeable);
            // In the air past the grace: not.
            GroundTrail jumped = walked_up(at);
            jumped.observe(at.x, at.y, at.z + 300, false, 0.2, GroundTrailRule{});
            const auto in_grace = contender_ground(at.x, at.y, at.z + 300, std::nullopt, jumped, 1.0, nullptr, which);
            assert(in_grace.grounded && *in_grace.floor_cm == 5000);
            const auto past = contender_ground(at.x, at.y, at.z + 300, std::nullopt, jumped, 2.0, nullptr, which);
            assert(!past.grounded && past.unnoticeable);
            // Moved 300 cm past the last grounded move without one: not known.
            const auto moved = contender_ground(at.x + 400, at.y, at.z, std::nullopt, trail, 0.5, nullptr, which);
            assert(!moved.grounded && moved.unnoticeable);
            // Perched on a fence (180 cm) or rock ledge (250 cm) above the landscape: grounded on the structure's own
            // floor, not flattened down onto the landscape 1.8-2.5 m below (Halcyon Gravepeak fence safespot).
            const At fence{at.x, at.y, 5180 + kStand};
            const auto fence_trail = walked_up(fence);
            const auto on_fence = contender_ground(fence.x, fence.y, fence.z, 5000.0, fence_trail, 0.5, nullptr, which);
            assert(on_fence.grounded && !on_fence.unnoticeable && on_fence.floor_cm && *on_fence.floor_cm == 5180);
            // Jumping off open landscape keeps the landscape takeoff floor (no false vertical gap during a fight jump).
            GroundTrail land_jump = walked_up(at);
            land_jump.observe(at.x, at.y, at.z + 180, false, 0.2, GroundTrailRule{});
            const auto air = contender_ground(at.x, at.y, at.z + 180, 5000.0, land_jump, 0.5, nullptr, which);
            assert(air.grounded && air.floor_cm && *air.floor_cm == 5000);
            // Mounted on a 180 cm rock above the landscape: grounded at the rock's elevation, not flattened to 5000.
            const auto rock_mount = walking(fence.z, 0.1);
            const auto mounted_rock =
                contender_ground(fence.x, fence.y, fence.z, 5000.0, ridden_up(fence), 0.5, &rock_mount, which);
            assert(mounted_rock.grounded && mounted_rock.floor_cm && *mounted_rock.floor_cm == 5180);
        }
        std::printf("  [ok] a walker is judged as before\n");
    }
    {
        // `notice.ignore_airborne` off: nobody is unnoticeable, grounded or not.
        ContenderGroundRule off = rule;
        off.ignore_airborne = false;
        const At rider{0, 0, 20000};
        const auto trail = ridden_up(rider);
        MountFooting footing;
        footing.observe(5, rider.z, 0.0);
        const auto flying = contender_ground(rider.x, rider.y, rider.z, std::nullopt, trail, 5.0, &footing, off);
        assert(!flying.grounded && !flying.unnoticeable);
        std::printf("  [ok] with ignore_airborne off a flyer is noticeable, and still not grounded\n");
    }
    {
        // `on_floor_now`: on a floor by a move seen now. A jump's grace keeps a walker or a rider `grounded` (a
        // creature does not drop somebody who jumps), on the floor they left, which need not be under them: that is
        // not a floor to claim the heights file is wrong about (`mount_summon_spot`, the mount in the air).
        const GroundTrailRule trail_rule;
        const At at{1000, 2000, 500 + kStand};
        const auto walker = walked_up(at);
        const auto standing = contender_ground(at.x, at.y, at.z, std::nullopt, walker, 0.2, nullptr, rule);
        assert(standing.grounded && standing.on_floor_now);
        // The landscape under them says so too.
        const auto on_landscape = contender_ground(at.x, at.y, at.z, 500.0, GroundTrail{}, 0.2, nullptr, rule);
        assert(on_landscape.grounded && on_landscape.on_floor_now);
        // A jump: grounded by the grace on the floor they left, 60 cm up and 20 cm on, but not on a floor now.
        auto jumper = walked_up(at);
        jumper.observe(at.x + 20, at.y, at.z + 60, false, 0.3, trail_rule);
        const auto jump = contender_ground(at.x + 20, at.y, at.z + 60, std::nullopt, jumper, 0.5, nullptr, rule);
        assert(jump.grounded && !jump.unnoticeable && jump.floor_cm && *jump.floor_cm == at.z - kStand);
        assert(!jump.on_floor_now);
        // Past the grace they are neither.
        const auto fall = contender_ground(at.x + 20, at.y, at.z - 900, std::nullopt, jumper, 0.3 + 1.6, nullptr, rule);
        assert(!fall.grounded && !fall.on_floor_now);
        // Landed: the next grounded move.
        jumper.observe(at.x + 40, at.y, at.z, true, 0.7, trail_rule);
        const auto landed = contender_ground(at.x + 40, at.y, at.z, std::nullopt, jumper, 0.8, nullptr, rule);
        assert(landed.grounded && landed.on_floor_now);
        // Never seen to move: grounded for a creature by the benefit of the doubt, but no move says it is a floor.
        const auto unseen = contender_ground(at.x, at.y, at.z, std::nullopt, GroundTrail{}, 0.0, nullptr, rule);
        assert(unseen.grounded && !unseen.on_floor_now);
        // A rider: a walking mount is on a floor now, a mount jumping (MOVE_Falling) only by the grace.
        const auto ridden = ridden_up(at);
        auto mount = walking(at.z);
        const auto riding = contender_ground(at.x, at.y, at.z, std::nullopt, ridden, 0.2, &mount, rule);
        assert(riding.grounded && riding.mounted && riding.on_floor_now);
        mount.observe(3, at.z + 60, 0.3);
        const auto rider_jump = contender_ground(at.x, at.y, at.z + 60, std::nullopt, ridden, 0.5, &mount, rule);
        assert(rider_jump.grounded && rider_jump.mounted && !rider_jump.on_floor_now);
        std::printf("  [ok] on_floor_now: a walk, the landscape and a walking mount yes; a jump's grace and a player never seen to move no\n");
    }
    {
        // The server's three lines that make the footing count, read from
        // the source: nothing above can see them, and without any one of
        // them every rider off the heights file's ground is unnoticeable
        // again with ctest still green.
        // 1. The receive path feeds each move on the ridden mount's channel
        //    to the footing, beside `where` (game_server_inbound.cpp).
        const auto inbound = read_source("src/net/game_server/game_server_inbound.cpp");
        const auto ride_moves = between(inbound, "if (it && it->active_mount && it->active_mount->channel == ch_idx) {",
                                        "} else if (it && it->active_boat");
        require(has(ride_moves, "it->active_mount->where = move->location;") &&
                    has(ride_moves, "it->active_mount->footing.observe(move->movement_mode, move->location[2],"),
                "the receive path feeds each ridden move's movement mode to ActiveMount::footing");
        // 2. `ride_mount`, the one place a mount becomes ridden, stands the
        //    footing on the ground for the new ride
        //    (game_server_inventory.cpp).
        const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
        const auto ride = between(inventory, "void GameServer::ride_mount(", "gets on {} (zone {}, socket {})");
        require(has(ride, "mount.ridden = true;") && has(ride, "mount.footing = aoc::world::MountFooting{};"),
                "ride_mount sets ridden and stands the footing on the ground");
        require(count(inventory, "ridden = true") == 1, "ride_mount is the only place a mount becomes ridden");
        // 3. `contender_floor` hands contender_ground the footing only while
        //    the mount is ridden -- a summoned mount nobody sits on is not
        //    the player's floor (npc_movement.inl).
        const auto movement = read_source("src/net/game_server/npc_movement.cpp");
        const auto floor = between(movement, "aoc::world::ContenderGround GameServer::contender_floor(const ClientState& cs",
                                   "creature_ai().ground_rule());");
        require(has(floor, "cs.active_mount && cs.active_mount->ridden ? &cs.active_mount->footing : nullptr") &&
                    has(floor, "steady_seconds(now), ridden,"),
                "contender_floor passes the footing only while the mount is ridden");
        // 4. `landscape_between` asks `visible_landscape` on both ends so
        //    node-platform terrain cuts agree with `contender_floor` (#1154).
        const auto landscape = between(movement, "bool GameServer::landscape_between(const aoc::world::NpcCombatant& npc",
                                       "ChaseOutcome GameServer::grounded_chase(");
        require(has(landscape, "visible_landscape(npc.x, npc.y)") &&
                    has(landscape, "visible_landscape(who.x_cm, who.y_cm)") &&
                    !has(landscape, "terrain().ground"),
                "landscape_between uses visible_landscape rather than raw terrain().ground");
        std::printf("  [ok] the receive path feeds the footing, ride_mount resets it, contender_floor asks it while ridden\n");
    }
    std::printf("test_contender_ground: ok\n");
    return 0;
}
