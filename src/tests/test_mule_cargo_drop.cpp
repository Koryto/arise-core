// A crate mule's cargo when the mule despawns (world/mule_cargo_drop.h,
// docs/trading.md 4.6 and section 6 "Mule cargo"): whether a despawn lays
// anything down, where each crate lands beside the mule, and what the writes
// leave -- every crate in one place once it is over, never in two, never in
// none, whatever the store does.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/mule_cargo_drop.h"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace aoc::world;
using aoc::items::ItemInstance;
using aoc::items::MuleCargo;

namespace {

bool near(double a, double b, double within = 1e-6) { return std::abs(a - b) <= within; }

/// A crate as a bag holds one: its instance, CrateGuid, node and quality.
ItemInstance crate(const char* id, uint32_t quality) {
    ItemInstance item;
    item.id = id;
    item.variant = {0x5429e8fa38110001ULL, 0};
    item.creation = aoc::items::ItemCreationState{quality, 1.0f, 1759400000};
    item.crate = aoc::items::CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
    return item;
}

}  // namespace

int main() {
    // ---- Whether a despawn lays anything down -------------------------------
    {
        // A loaded crate mule with the rule on, read this session, not out
        // anywhere else: its crates go on the ground.
        assert(decide_mule_cargo_drop(true, true, true, 2, false) == MuleCargoDrop::Drop);
        assert(decide_mule_cargo_drop(true, true, true, 1, false) == MuleCargoDrop::Drop);
        // Every other mount says nothing at all.
        assert(decide_mule_cargo_drop(true, false, true, 2, false) == MuleCargoDrop::NoBags);
        assert(decide_mule_cargo_drop(false, false, false, 0, true) == MuleCargoDrop::NoBags);
        // Bags that were never read are not empty bags: nothing is known to
        // lay down, and nothing is stored over them.
        assert(decide_mule_cargo_drop(true, true, false, 0, false) == MuleCargoDrop::NotRead);
        assert(decide_mule_cargo_drop(true, true, true, 0, false) == MuleCargoDrop::Empty);
        // The switch off: the old rule, the bags keep them.
        assert(decide_mule_cargo_drop(false, true, true, 2, false) == MuleCargoDrop::Off);
        // The same mule out again on another connection keeps its bags.
        assert(decide_mule_cargo_drop(true, true, true, 2, true) == MuleCargoDrop::OutElsewhere);
        for (const auto decision : {MuleCargoDrop::Drop, MuleCargoDrop::NoBags, MuleCargoDrop::NotRead,
                                    MuleCargoDrop::Empty, MuleCargoDrop::Off, MuleCargoDrop::OutElsewhere})
            assert(!mule_cargo_drop_reason(decision).empty());
    }

    // ---- A store whose outcome is unknown, read again ------------------------
    {
        aoc::items::MuleCargo before;
        before.bags[0] = aoc::items::ItemInstance{"crate-a", {1, 0}, std::nullopt, 1};
        before.bags[1] = aoc::items::ItemInstance{"crate-b", {1, 0}, std::nullopt, 1};
        const MuleBagsLaid both{true, true}, first{true, false};
        aoc::items::MuleCargo empty, kept_b = empty;
        kept_b.bags[1] = before.bags[1];
        // The rows hold the emptied bags: stored after all, the crates stay on the ground.
        assert(emptied_bags_read(empty, before, both) == EmptiedBagsRead::Stored);
        // The rows still hold the crates: the commit did not land, they go back into their bags.
        assert(emptied_bags_read(before, before, both) == EmptiedBagsRead::NotStored);
        // Only the laid bag counts: crate-b stayed in its bag and comes back from Postgres a little different (a float
        // durability), which says nothing about this store.
        auto drifted = kept_b;
        drifted.bags[1]->quantity = 2;
        assert(emptied_bags_read(drifted, before, first) == EmptiedBagsRead::Stored);
        // The rows cannot be read, or hold half of it: unknown, never a crate in two places.
        assert(emptied_bags_read(std::nullopt, before, both) == EmptiedBagsRead::Unknown);
        assert(emptied_bags_read(kept_b, before, both) == EmptiedBagsRead::Unknown);
    }

    // ---- Where each crate lands ---------------------------------------------
    {
        const std::array<double, 3> mule{1000.0, 2000.0, 5000.0};
        // Facing +X (yaw 0): its left is -Y, its right +Y, a metre out.
        const auto left = mule_crate_spot(mule, 0, 0, {});
        const auto right = mule_crate_spot(mule, 0, 1, {});
        assert(near(left.x, 1000) && near(left.y, 1900) && near(left.yaw_deg, 0));
        assert(near(right.x, 1000) && near(right.y, 2100));
        // The two crates of one mule never overlap.
        assert(std::hypot(left.x - right.x, left.y - right.y) >= kMuleCrateClearCm);
        // Facing +Y (yaw 90): its left is +X.
        const auto turned = mule_crate_spot(mule, 90, 0, {});
        assert(near(turned.x, 1100) && near(turned.y, 2000, 1e-6) && near(turned.yaw_deg, 90));
        // A yaw out of range is wrapped, and the crate faces the mule's way.
        const auto wrapped = mule_crate_spot(mule, -270, 0, {});
        assert(near(wrapped.x, turned.x) && near(wrapped.y, turned.y) && near(wrapped.yaw_deg, 90));

        // A crate already lying on the spot moves this one out along the
        // same side, a crate's width at a time.
        const std::vector<std::array<double, 3>> taken{{1000, 1900, 4929.6}};
        const auto moved = mule_crate_spot(mule, 0, 0, taken);
        assert(near(moved.x, 1000) && near(moved.y, 2000 - kMuleCrateSideCm - kMuleCrateClearCm));
        // ... and the other side is not moved by it.
        const auto other_side = mule_crate_spot(mule, 0, 1, taken);
        assert(near(other_side.y, 2100));
        // Two in the way, the third spot out.
        const auto further = mule_crate_spot(mule, 0, 0, {{1000, 1900, 4929.6}, {1010, 1810, 4929.6}});
        assert(near(further.y, 2000 - kMuleCrateSideCm - 2 * kMuleCrateClearCm));
        // A crate on another floor (a town's, 50 m up) is not in the way.
        const auto upstairs = mule_crate_spot(mule, 0, 0, {{1000, 1900, 10000}});
        assert(near(upstairs.y, 1900));
        // Every spot along the side taken: the first one anyway -- a crate on
        // another is better than one not laid down.
        std::vector<std::array<double, 3>> crowded;
        for (int tried = 0; tried < kMuleCrateTries; ++tried)
            crowded.push_back({1000, 2000 - kMuleCrateSideCm - tried * kMuleCrateClearCm, 4929.6});
        const auto anyway = mule_crate_spot(mule, 0, 0, crowded);
        assert(near(anyway.x, left.x) && near(anyway.y, left.y));
    }
    {
        // Its height. Without the landscape's heights, from the mule's own z
        // as crate_landing takes a dropper's: 70.4 cm under it, resting 30.2
        // above that.
        const MuleCrateSpot spot{10, 20, 45};
        const auto flat = mule_crate_landing(spot, 5640.2, std::nullopt);
        assert(near(flat.spawn[0], 10) && near(flat.spawn[1], 20) && near(flat.yaw_deg, 45));
        assert(near(flat.spawn[2], 5640.2 - 70.4) && near(flat.rest[2], 5640.2 - 70.4 + 30.2));
        assert(near(flat.rest[0], flat.spawn[0]) && near(flat.rest[1], flat.spawn[1]));
        // A mule that never moved stands at its owner's height: its crate
        // lands as high as the owner's own crate dropped from the back.
        const auto from_back = crate_landing({0, 0, 5640.2}, 0);
        assert(near(flat.spawn[2], from_back.spawn[2]) && near(flat.rest[2], from_back.rest[2]));
        // On the landscape: as high over the ground at the spot as a crate
        // dropped from a back lands over the dropper's ground.
        const double ground = 8002.9;  // Lionhold's, 74.7 cm under a player's reported 8077.6
        const auto on_ground = mule_crate_landing(spot, 9000, ground);
        const auto back_there = crate_landing({0, 0, ground + TerrainHeights::kCapsuleMiddleAboveGroundCm}, 0);
        assert(near(on_ground.spawn[2], back_there.spawn[2]) && near(on_ground.rest[2], back_there.rest[2]));
        assert(near(on_ground.spawn[2], ground + 74.7 - 70.4));
    }

    // ---- What the writes leave ---------------------------------------------
    {
        MuleCargo full;
        full.bags = {crate("aaaa", 1), crate("bbbb", 16)};
        // Both laid down and stored: both on the ground, both bags empty.
        const MuleBagsLaid both{true, true};
        assert(mule_drop_stores(full, both));
        assert(cargo_after_drop(full, both).empty());
        const auto stored = mule_drop_outcome(full, both, true);
        assert(stored[0] == MuleBagOutcome::OnGround && stored[1] == MuleBagOutcome::OnGround);
        assert(cargo_after_outcome(full, stored).empty());
        // The store refused: both put back, the bags as they were -- the same
        // instances, CrateGuid, node and quality.
        const auto refused = mule_drop_outcome(full, both, false);
        assert(refused[0] == MuleBagOutcome::PutBack && refused[1] == MuleBagOutcome::PutBack);
        assert(cargo_after_outcome(full, refused) == full);
        assert(cargo_after_outcome(full, refused).bags[1]->crate == crate("bbbb", 16).crate);
        // One could not be laid down: it stays in its bag, the other goes,
        // and the bags are stored with the one left.
        const MuleBagsLaid first{true, false};
        const auto partial = cargo_after_drop(full, first);
        assert(!partial.bags[0] && partial.bags[1] && partial.bags[1]->id == "bbbb" && partial.loaded() == 1);
        const auto half = mule_drop_outcome(full, first, true);
        assert(half[0] == MuleBagOutcome::OnGround && half[1] == MuleBagOutcome::StaysInBag);
        assert(cargo_after_outcome(full, half) == partial);
        // None laid down: nothing to store.
        assert(!mule_drop_stores(full, {false, false}));
        // An empty bag is empty, whatever the caller says it laid.
        MuleCargo one;
        one.bags[1] = crate("cccc", 6);
        assert(!mule_drop_stores(one, {true, false}));
        assert(mule_drop_outcome(one, {true, true}, true)[0] == MuleBagOutcome::Empty);
    }
    {
        // #646: the crates laid down get a row of item.ground_crates in the commit that stores the bags without them -- exactly the
        // crates that leave their bag, none that stays in it (both rows would put the instance in two tables at COMMIT, migration 31).
        MuleCargo full;
        full.bags = {crate("aaaa", 1), crate("bbbb", 16)};
        assert(mule_ground_rows(full, {true, true}, true) == (MuleBagsLaid{true, true}));
        assert(mule_ground_rows(full, {true, false}, true) == (MuleBagsLaid{true, false}));   // bag 2 could not be laid down: it stays, with its bag row only
        assert(mule_ground_rows(full, {false, true}, true) == (MuleBagsLaid{false, true}));
        assert(mule_ground_rows(full, {false, false}, true) == (MuleBagsLaid{false, false}));
        // An owner whose bags are memory only has no row to write against: nothing is written, the crates lie in memory.
        assert(mule_ground_rows(full, {true, true}, false) == (MuleBagsLaid{false, false}));
        // An empty bag has no crate to give a row, whatever the caller says it laid.
        MuleCargo one;
        one.bags[1] = crate("cccc", 6);
        assert(mule_ground_rows(one, {true, true}, true) == (MuleBagsLaid{false, true}));
        // The rows are the bags that are emptied: the bags before and the bags stored differ in exactly the bags that get a row.
        for (int laid_bits = 0; laid_bits < 4; ++laid_bits) {
            const MuleBagsLaid laid{(laid_bits & 1) != 0, (laid_bits & 2) != 0};
            const auto rows = mule_ground_rows(full, laid, true);
            const auto stored = cargo_after_drop(full, laid);
            for (size_t bag = 0; bag < 2; ++bag) assert(rows[bag] == (full.bags[bag] && !stored.bags[bag]));
        }
    }
    {
        // Every case: each crate ends in exactly one place, the ground or its
        // bag -- never both, never none.
        for (int loaded = 0; loaded < 4; ++loaded)
            for (int laid_bits = 0; laid_bits < 4; ++laid_bits)
                for (const bool store_took : {false, true}) {
                    MuleCargo before;
                    if (loaded & 1) before.bags[0] = crate("aaaa", 1);
                    if (loaded & 2) before.bags[1] = crate("bbbb", 2);
                    const MuleBagsLaid laid{(laid_bits & 1) != 0, (laid_bits & 2) != 0};
                    // The store is asked only when something was laid down;
                    // when it is not asked, nothing is laid that it refused.
                    const bool stored = mule_drop_stores(before, laid) ? store_took : true;
                    const auto outcome = mule_drop_outcome(before, laid, stored);
                    const auto after = cargo_after_outcome(before, outcome);
                    for (size_t bag = 0; bag < 2; ++bag) {
                        const bool on_ground = outcome[bag] == MuleBagOutcome::OnGround;
                        const bool in_bag = after.bags[bag].has_value();
                        assert(before.bags[bag] ? on_ground != in_bag : !on_ground && !in_bag);
                        if (in_bag) assert(after.bags[bag] == before.bags[bag]);
                    }
                    // What the store was given is what memory keeps once it took it.
                    if (stored && mule_drop_stores(before, laid))
                        assert(cargo_after_drop(before, laid) == after);
                }
    }

    {
        // Round 18 #9: a killed mule's crates, or those of a mule put away while its owner lay dead (ridden or not), are loot
        // (DroppedCrate::mule_lost) -- refused to a picker on probation; a dismissal, another summon or a departure are not.
        assert(mule_crates_lost(true, false) && mule_crates_lost(false, true) && mule_crates_lost(true, true));
        assert(!mule_crates_lost(false, false));
        std::puts("  [ok] a killed mule's or a dead owner's crates are loot, a dismissed mule's are not");
    }

    std::puts("test_mule_cargo_drop: all passed");
    return 0;
}
