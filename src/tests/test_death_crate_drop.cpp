// A crate on the back when its carrier dies (world/death_crate_drop.h,
// world/death_crate_ledger.h; docs/trading.md section 6, "A carrier's
// death"): once a death, never in the killing blow's frame, retried while
// a drop cannot be made and given its last chance at a revive in place;
// what a look at the back comes to under the switch; and where the crate
// lands -- where a drop of theirs would have put it, on the floor under it.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/death_crate_drop.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

using namespace aoc::world;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

bool near(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    auto text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());   // a checkout with CRLF line ends reads the same
    return text;
}

/// The text of the function that starts at `first`, to the closing brace at the start of a line.
std::string_view function_body(std::string_view source, std::string_view first) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find("\n}\n", begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

}  // namespace

int main() {
    const auto t0 = Clock::time_point{} + 1000h;

    // ---- Once a death ---------------------------------------------------------
    {
        DeathCrateLedger ledger;
        // Alive: nothing, whatever the ledger holds.
        assert(ledger.step(false, t0, t0 + 1s) == DeathCrateStep::Alive);
        assert(ledger.step(false, {}, t0) == DeathCrateStep::Alive);
        // Dead: not in the killing blow's frame, from a combat tick after.
        assert(ledger.step(true, t0, t0) == DeathCrateStep::Wait);
        assert(ledger.step(true, t0, t0 + 15ms) == DeathCrateStep::Wait);
        assert(ledger.step(true, t0, t0 + kDeathCrateSettle) == DeathCrateStep::Look);
        assert(ledger.step(true, t0, t0 + 200ms) == DeathCrateStep::Look);
        // Settled -- laid down, none on the back, or the switch off -- it is
        // never looked at again for this death, not even at the revive.
        ledger.settled(t0);
        assert(ledger.step(true, t0, t0 + 400ms) == DeathCrateStep::Settled);
        assert(ledger.step(true, t0, t0 + 29s) == DeathCrateStep::Settled);
        assert(ledger.step(true, t0, t0 + 29s, true) == DeathCrateStep::Settled);
        // A new death is its own: a crate picked up again after the revive
        // comes off at the next one.
        const auto t1 = t0 + 60s;
        assert(ledger.step(true, t1, t1 + 5ms) == DeathCrateStep::Wait);
        assert(ledger.step(true, t1, t1 + 200ms) == DeathCrateStep::Look);
    }

    // ---- A drop that cannot be made yet -----------------------------------------
    {
        DeathCrateLedger ledger;
        // The keepalive's first look fails (the inventory unread, nowhere
        // known, no NetGUID block, the store refusing): the crate stays on
        // the back, and the first failure is the one worth a warning.
        assert(ledger.step(true, t0, t0 + 200ms) == DeathCrateStep::Look);
        assert(ledger.failed(t0, t0 + 200ms) == 1);
        // Not asked again until the retry is due...
        assert(ledger.step(true, t0, t0 + 400ms) == DeathCrateStep::Wait);
        assert(ledger.step(true, t0, t0 + 200ms + kDeathCrateRetry - 1ms) == DeathCrateStep::Wait);
        // ...then again, and again a second after each failure.
        assert(ledger.step(true, t0, t0 + 200ms + kDeathCrateRetry) == DeathCrateStep::Look);
        assert(ledger.failed(t0, t0 + 1200ms) == 2);
        assert(ledger.step(true, t0, t0 + 1400ms) == DeathCrateStep::Wait);
        // A revive in place is this death's last chance: the retry does not
        // hold it back.
        assert(ledger.step(true, t0, t0 + 1400ms, true) == DeathCrateStep::Look);
        // It works: settled, and nothing pending any more.
        ledger.settled(t0);
        assert(ledger.step(true, t0, t0 + 3s) == DeathCrateStep::Settled);
        assert(!ledger.failing_for && ledger.failures == 0);
        // A later death's failures count from one again, and an old death's
        // retry does not hold a new one back.
        const auto t1 = t0 + 90s;
        assert(ledger.failed(t1, t1 + 200ms) == 1);
        const auto t2 = t1 + 60s;
        assert(ledger.step(true, t2, t2 + 200ms) == DeathCrateStep::Look);
        assert(ledger.failed(t2, t2 + 200ms) == 1);
    }

    // ---- A revive before any keepalive looked ----------------------------------
    {
        // `!revive` (or the edit inbox) a moment after the blow, before the
        // settle: the revive in place lays it down.
        DeathCrateLedger ledger;
        assert(ledger.step(true, t0, t0 + 5ms) == DeathCrateStep::Wait);
        assert(ledger.step(true, t0, t0 + 5ms, true) == DeathCrateStep::Look);
        ledger.settled(t0);
        assert(ledger.step(true, t0, t0 + 6ms, true) == DeathCrateStep::Settled);
    }

    // ---- What a look at the back comes to --------------------------------------
    {
        // Nothing on the back is nothing to do, whatever the switch says or
        // whether anyone knows where they died: settled.
        for (const bool rule : {true, false})
            for (const bool known : {true, false}) {
                assert(decide_death_crate(rule, false, known) == DeathCrateFate::NoCrate);
            }
        // The switch off: it stays on the back, settled -- the rule as it was
        // before 2026-10-04.
        assert(decide_death_crate(false, true, true) == DeathCrateFate::Off);
        assert(decide_death_crate(false, true, false) == DeathCrateFate::Off);
        // Nowhere known to put it: it stays on the back, and is tried again.
        assert(decide_death_crate(true, true, false) == DeathCrateFate::NowhereKnown);
        // On, a crate, a place: laid on the ground.
        assert(decide_death_crate(true, true, true) == DeathCrateFate::Drop);
        assert(death_crate_settles(DeathCrateFate::NoCrate) && death_crate_settles(DeathCrateFate::Off));
        assert(!death_crate_settles(DeathCrateFate::NowhereKnown));
        // A drop settles only once the crate is on the ground.
        assert(!death_crate_settles(DeathCrateFate::Drop));
        for (const auto fate : {DeathCrateFate::NoCrate, DeathCrateFate::Off, DeathCrateFate::NowhereKnown,
                                DeathCrateFate::Drop})
            assert(!death_crate_reason(fate).empty());
    }

    // ---- Where it lands ---------------------------------------------------------
    {
        // No floor known there: exactly where a General_DropCrate of theirs
        // lands (CoA's drop: pawn (-1268191.7, -464194.7, 5640.2) yaw 41.078,
        // the crate at (-1268138.9, -464148.7, 5569.8), resting at z 5600).
        const std::array<double, 3> coa{-1268191.7, -464194.7, 5640.2};
        const auto alive = crate_landing(coa, 41.077880859375);
        const auto dead = death_crate_landing(coa, 41.077880859375, std::nullopt);
        for (int i = 0; i < 3; ++i) assert(dead.spawn[i] == alive.spawn[i] && dead.rest[i] == alive.rest[i]);
        assert(dead.yaw_deg == alive.yaw_deg);
        assert(std::abs(dead.spawn[0] - -1268138.9) < 0.1 && std::abs(dead.spawn[1] - -464148.7) < 0.1);
        assert(std::abs(dead.rest[2] - 5600.0) < 0.01);

        // Standing on the floor (their middle 74.7 cm over it): the floor
        // gives the same height a living drop does.
        const double floor = 5640.2 - TerrainHeights::kCapsuleMiddleAboveGroundCm;
        assert(near(death_crate_feet_z(5640.2), floor));
        const auto standing = death_crate_landing(coa, 41.077880859375, floor);
        assert(near(standing.spawn[2], alive.spawn[2], 1e-9) && near(standing.rest[2], alive.rest[2], 1e-9));

        // Killed in the air past a jump, 1.5 m up, or in a mule's saddle: the
        // crate still lies on the floor under the spot, not in the air --
        // at the same x and y, 70 cm ahead at their yaw.
        const std::array<double, 3> jumping{coa[0], coa[1], coa[2] + 150.0};
        const auto in_air = death_crate_landing(jumping, 41.077880859375, floor);
        assert(in_air.spawn[0] == alive.spawn[0] && in_air.spawn[1] == alive.spawn[1]);
        assert(near(in_air.spawn[2], alive.spawn[2], 1e-9) && near(in_air.rest[2], alive.rest[2], 1e-9));
        assert(near(in_air.rest[2] - in_air.spawn[2], kCrateRestAboveSpawnCm));
        // Without a floor, the air is all there is: 150 cm higher.
        assert(near(death_crate_landing(jumping, 41.077880859375, std::nullopt).spawn[2], alive.spawn[2] + 150.0, 1e-9));

        // A floor a step up the slope ahead (or down it) is followed: the
        // crate lies as high over it as a dropped one over its dropper's.
        const auto uphill = death_crate_landing(coa, 41.077880859375, floor + 40.0);
        assert(near(uphill.spawn[2], alive.spawn[2] + 40.0, 1e-9));
        assert(near(uphill.spawn[2] - (floor + 40.0),
                    TerrainHeights::kCapsuleMiddleAboveGroundCm - kCrateBelowPawnCm, 1e-9));
        const auto downhill = death_crate_landing(coa, 41.077880859375, floor - 60.0);
        assert(near(downhill.rest[2], alive.rest[2] - 60.0, 1e-9));

        // Facing is theirs, wrapped, as a drop's.
        const auto west = death_crate_landing({0, 0, 1000}, -90.0, 925.3);
        assert(near(west.yaw_deg, 270.0) && near(west.spawn[0], 0.0, 1e-9) && near(west.spawn[1], -kCrateAheadCm, 1e-9));
        // The floor is looked for within the 3 m band a despawning mule's
        // crates take the landscape within.
        assert(kDeathCrateFloorReachCm == 300.0);
    }

    // ---- The same crate ------------------------------------------------------------
    {
        // On the ground it is the item it was on the back -- instance GUID,
        // CrateGuid, node and quality -- and says it was its carrier's death
        // that put it there.
        aoc::items::ItemInstance item;
        item.id = "11112222333344445555666677778888";
        item.variant = {0x5429e8fa38110001ULL, 0};
        item.creation = aoc::items::ItemCreationState{3, 1.0f, 1759400000};
        item.crate = aoc::items::CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
        DroppedCrates ground;
        DroppedCrate laid;
        laid.item = item;
        laid.dropped_by_id = "abc";
        laid.dropped_by_name = "Kenways";
        laid.landing = death_crate_landing({0, 0, 1000}, 0, 925.3);
        assert(!laid.died);  // a drop's, by default
        laid.died = true;
        const auto& added = ground.add(laid);
        const auto* found = ground.find(added.serial);
        assert(found && found->died && found->came_from.empty());
        assert(found->item.id == item.id && found->item.crate->crate_guid == item.crate->crate_guid);
        assert(found->item.crate->node_purchased_from == item.crate->node_purchased_from);
        assert(found->item.creation->quality == 3 && found->item.crate == item.crate);
        assert(found->item.variant.item_id == item.variant.item_id);
    }

    // ---- The floor under a crate laid down for a carrier who is gone (#646) -------------------
    {
        // `crate_floor_landing` is the rule a death and a logout both take: the floor 70 cm ahead, within reach of the feet,
        // from the landscape and the structures there, else the carrier's own height.
        const auto no_landscape = [](double, double) -> std::optional<double> { return std::nullopt; };
        const auto landscape_at = [](double ground) {
            return [ground](double, double) -> std::optional<double> { return ground; };
        };
        const auto no_structures = [](double, double) { return std::vector<double>{}; };
        const auto middle = [](double feet) { return feet + TerrainHeights::kCapsuleMiddleAboveGroundCm; };

        // Standing on the landscape: where a General_DropCrate of theirs would have put it; the ground is asked where the
        // crate lies, 70 cm ahead, not under the pawn.
        {
            double asked_x = 0, asked_y = 0;
            const auto landscape = [&](double x, double y) -> std::optional<double> {
                asked_x = x;
                asked_y = y;
                return 5000.0;
            };
            const std::array<double, 3> pawn{1000, 2000, middle(5000)};
            const auto found = crate_floor_landing(pawn, 0, landscape, no_structures);
            const auto living = crate_landing(pawn, 0);
            assert(found.floor_z && near(*found.floor_z, 5000.0) && near(found.feet_z, 5000.0));
            assert(near(found.landing.spawn[2], living.spawn[2], 1e-9) && near(found.landing.rest[2], living.rest[2], 1e-9));
            assert(near(asked_x, 1070.0, 1e-9) && near(asked_y, 2000.0, 1e-9));
            assert(near(found.landing.spawn[0], 1070.0, 1e-9) && near(found.landing.spawn[1], 2000.0, 1e-9));
        }

        // Left from the air, 1.5 m over the landscape (a jump, a door frame): the crate lies on the landscape, not 1.5 m up.
        {
            const std::array<double, 3> pawn{0, 0, middle(5000) + 150.0};
            const auto found = crate_floor_landing(pawn, 90, landscape_at(5000), no_structures);
            const auto hanging = crate_landing(pawn, 90);
            assert(found.floor_z && near(*found.floor_z, 5000.0));
            assert(near(found.landing.spawn[2], hanging.spawn[2] - 150.0, 1e-9));
            assert(near(found.landing.rest[2] - found.landing.spawn[2], kCrateRestAboveSpawnCm));
            assert(near(found.landing.yaw_deg, 90.0) && near(found.landing.spawn[1], kCrateAheadCm, 1e-9));
        }

        // A dock 2 m over the landscape, the carrier on it: the dock, so the crate is not left under it. With the dock not
        // looked at, the landscape 2 m under it would take the crate (the bug the structures are for).
        {
            constexpr double landscape = 1000, dock = 1200;
            const std::array<double, 3> pawn{0, 0, middle(dock)};
            const auto structures = [&](double, double) { return std::vector<double>{dock}; };
            const auto found = crate_floor_landing(pawn, 0, landscape_at(landscape), structures);
            assert(found.floor_z && *found.floor_z == dock);
            assert(found.landing.rest[2] > dock);
            assert(near(found.landing.spawn[2], death_crate_landing(pawn, 0, dock).spawn[2], 1e-9));
            const auto bare = crate_floor_landing(pawn, 0, landscape_at(landscape), no_structures);
            assert(bare.floor_z && *bare.floor_z == landscape && bare.landing.rest[2] < dock);
        }

        // Past the reach (over deep water, 5 m from the nearest ground): no floor, the carrier's own height, as a living
        // drop from there.
        {
            const std::array<double, 3> pawn{0, 0, middle(5000)};
            const auto distant = crate_floor_landing(pawn, 41.077880859375, landscape_at(5000.0 - 500.0), no_structures);
            const auto living = crate_landing(pawn, 41.077880859375);
            assert(!distant.floor_z && near(distant.feet_z, 5000.0));
            for (int i = 0; i < 3; ++i)
                assert(distant.landing.spawn[i] == living.spawn[i] && distant.landing.rest[i] == living.rest[i]);
            const auto none = crate_floor_landing(pawn, 41.077880859375, no_landscape, no_structures);
            assert(!none.floor_z && none.landing.spawn[2] == living.spawn[2]);
        }

        // A walkway under a dock over the landscape: the floor nearest the feet wins.
        {
            const std::array<double, 3> pawn{0, 0, middle(1110)};
            const auto structures = [](double, double) { return std::vector<double>{1200, 1100}; };
            const auto found = crate_floor_landing(pawn, 0, landscape_at(1000), structures);
            assert(found.floor_z && *found.floor_z == 1100);
        }

        // #1794, Loki 2026-12-04 03:08:37: Runeflinger left mounted and his crate rested at z 16545 ("no floor known
        // there: at their own height"), 340 cm over the ground his mule's saddle-bag crates rested on (16205) in the
        // same second. From the rider's seat no floor lies within reach; from the mount's own location (the one its
        // saddle bags' crates are laid from, `ActiveMount::where`), the ground, where the crate rests as theirs did.
        {
            constexpr double ground = 16205.0 - kCrateRestAboveSpawnCm - TerrainHeights::kCapsuleMiddleAboveGroundCm +
                                      kCrateBelowPawnCm;
            const std::array<double, 3> seat{-903911.0, 603470.0, 16545.0 - kCrateRestAboveSpawnCm + kCrateBelowPawnCm};
            const auto from_seat = crate_floor_landing(seat, 0, landscape_at(ground), no_structures);
            assert(!from_seat.floor_z && near(from_seat.landing.rest[2], 16545.0, 1e-6));
            assert(near(from_seat.feet_z - ground, 340.0, 0.5));
            const std::array<double, 3> mount{seat[0], seat[1], middle(ground)};
            const auto from_mount = crate_floor_landing(mount, 0, landscape_at(ground), no_structures);
            assert(from_mount.floor_z && near(*from_mount.floor_z, ground) && near(from_mount.landing.rest[2], 16205.0));
        }
    }

    // ---- One rule for the floor, at a death and at a logout (#646) ----------------------
    {
        // The component's sink is the server's (it needs a database), so the call sites are pinned: a crate laid down
        // for a carrier who left the world takes the floor by the death's rule, not the pawn's own height.
        const std::filesystem::path root = AOC_REPO_ROOT;
        const auto source = read_source(root / "src/features/inventory/net/carried_crate_transfer.cpp");   // the logout drop and the death drop are the component's
        const auto departed = function_body(source, "void CarriedCrateTransfer::drop_departed(");
        const auto death = function_body(source, "void CarriedCrateTransfer::settle_death_unguarded(");
        assert(departed.find("floor_landing(sink_,") != std::string_view::npos);
        assert(death.find("floor_landing(sink_,") != std::string_view::npos);
        // Neither lays its own: the helper is the one place the floor is looked for, and it asks the landscape and the
        // structures there.
        assert(departed.find("crate_landing(") == std::string_view::npos);
        assert(death.find("crate_floor_z(") == std::string_view::npos);
        const auto helper = function_body(source, "aoc::world::CrateFloorLanding floor_landing(");
        assert(helper.find("aoc::world::crate_floor_landing(") != std::string_view::npos);
        assert(helper.find("sink.ground(") != std::string_view::npos);
        assert(helper.find("sink.structure_floors(") != std::string_view::npos);
        // #1794: a ridden carrier departs from the mount's own location, not the seat's.
        const auto server = read_source(root / "src/net/game_server/crate_drop.cpp");
        const auto note = function_body(server, "void GameServer::note_departing_carrier(");
        assert(note.find("cs.active_mount && cs.active_mount->ridden") != std::string_view::npos);
        assert(note.find("riding ? cs.active_mount->where : *cs.position_current") != std::string_view::npos);
    }

    std::puts("test_death_crate_drop: all passed");
    return 0;
}
