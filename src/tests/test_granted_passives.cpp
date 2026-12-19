// The rules that decide which passive effects stand on a character from its skill tree.
#include "net/character/granted_passives.h"

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

using aoc::net::settle_passives;

int main() {
    // 1. Empty input sets for living and dead characters produce an empty standing set with no callbacks.
    {
        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const auto alive_res = settle_passives(false, std::set<uint64_t>{}, std::set<uint64_t>{}, grant, revoke);
        assert(alive_res.empty());
        assert(granted.empty());
        assert(revoked.empty());

        const auto dead_res = settle_passives(true, std::set<uint64_t>{}, std::set<uint64_t>{}, grant, revoke);
        assert(dead_res.empty());
        assert(granted.empty());
        assert(revoked.empty());
    }

    // 2. A dead character holds standing passives unchanged and makes no grant or revoke calls.
    {
        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const std::set<uint64_t> initial{101ULL, 202ULL};
        const std::set<uint64_t> wanted{303ULL, 404ULL};

        // When dead, standing is returned verbatim; wanted additions and standing removals do not move.
        const auto res = settle_passives(true, wanted, initial, grant, revoke);
        assert((res == initial));
        assert(granted.empty());
        assert(revoked.empty());

        // When standing is empty on a corpse, wanted additions are also ignored.
        const auto res_empty = settle_passives(true, wanted, std::set<uint64_t>{}, grant, revoke);
        assert(res_empty.empty());
        assert(granted.empty());
        assert(revoked.empty());

        // When wanted is empty on a corpse, standing passives are preserved without revocation.
        const auto res_keep = settle_passives(true, std::set<uint64_t>{}, initial, grant, revoke);
        assert((res_keep == initial));
        assert(granted.empty());
        assert(revoked.empty());
    }

    // 3. A single wanted passive is granted once and not asked for again when already standing.
    {
        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const std::set<uint64_t> wanted{42ULL};
        const auto standing1 = settle_passives(false, wanted, std::set<uint64_t>{}, grant, revoke);
        assert((standing1 == wanted));
        assert((granted == std::vector<uint64_t>{42ULL}));
        assert(revoked.empty());

        // Second pass with the passive already standing: neither grant nor revoke is called.
        const auto standing2 = settle_passives(false, wanted, standing1, grant, revoke);
        assert((standing2 == wanted));
        assert((granted == std::vector<uint64_t>{42ULL}));
        assert(revoked.empty());
    }

    // 4. A grant that returns false is not recorded as standing and is asked for again on the next pass.
    {
        std::vector<uint64_t> granted;
        bool allow = false;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return allow; };
        const auto no_revoke = [](uint64_t) { assert(false); };

        const std::set<uint64_t> wanted{77ULL};
        const auto pass1 = settle_passives(false, wanted, std::set<uint64_t>{}, grant, no_revoke);
        assert(pass1.empty());
        assert((granted == std::vector<uint64_t>{77ULL}));

        // Second pass: grant now succeeds, passive is recorded as standing.
        allow = true;
        const auto pass2 = settle_passives(false, wanted, pass1, grant, no_revoke);
        assert((pass2 == wanted));
        assert((granted == std::vector<uint64_t>{77ULL, 77ULL}));
    }

    // 5. Multiple wanted passives evaluate grant individually and record only the accepted subset.
    {
        std::vector<uint64_t> asked;
        const auto grant = [&](uint64_t effect) {
            asked.push_back(effect);
            return effect != 200ULL;  // accept 100 and 300, refuse 200
        };
        const auto no_revoke = [](uint64_t) { assert(false); };

        const std::set<uint64_t> wanted{100ULL, 200ULL, 300ULL};
        const auto pass1 = settle_passives(false, wanted, std::set<uint64_t>{}, grant, no_revoke);
        assert((pass1 == std::set<uint64_t>{100ULL, 300ULL}));
        assert((asked == std::vector<uint64_t>{100ULL, 200ULL, 300ULL}));

        // Next pass: only the refused passive (200) is queried again; standing 100 and 300 are skipped.
        asked.clear();
        const auto pass2 = settle_passives(false, wanted, pass1, grant, no_revoke);
        assert((pass2 == std::set<uint64_t>{100ULL, 300ULL}));
        assert((asked == std::vector<uint64_t>{200ULL}));
    }

    // 6. Passives standing that are no longer wanted are revoked in ascending order and erased.
    {
        std::vector<uint64_t> revoked;
        const auto no_grant = [](uint64_t) { assert(false); return false; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const std::set<uint64_t> initial{10ULL, 20ULL, 30ULL};
        const std::set<uint64_t> wanted{20ULL};

        const auto result = settle_passives(false, wanted, initial, no_grant, revoke);
        assert((result == wanted));
        assert((revoked == std::vector<uint64_t>{10ULL, 30ULL}));

        // Revoking all standing passives when wanted is empty.
        revoked.clear();
        const auto empty_result = settle_passives(false, std::set<uint64_t>{}, result, no_grant, revoke);
        assert(empty_result.empty());
        assert((revoked == std::vector<uint64_t>{20ULL}));
    }

    // 7. Disjoint wanted and standing sets grant all new passives before revoking old ones.
    {
        std::vector<std::string> order;
        const auto grant = [&](uint64_t effect) {
            order.push_back("grant " + std::to_string(effect));
            return true;
        };
        const auto revoke = [&](uint64_t effect) {
            order.push_back("revoke " + std::to_string(effect));
        };

        const std::set<uint64_t> standing{1ULL, 2ULL};
        const std::set<uint64_t> wanted{3ULL, 4ULL};

        const auto result = settle_passives(false, wanted, standing, grant, revoke);
        assert((result == wanted));
        const std::vector<std::string> expected_order{
            "grant 3", "grant 4", "revoke 1", "revoke 2"
        };
        assert((order == expected_order));
    }

    // 8. Overlapping wanted and standing sets grant only the additions and revoke only the removals.
    {
        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const std::set<uint64_t> standing{10ULL, 20ULL, 30ULL};
        const std::set<uint64_t> wanted{20ULL, 30ULL, 40ULL};

        const auto result = settle_passives(false, wanted, standing, grant, revoke);
        assert((result == wanted));
        assert((granted == std::vector<uint64_t>{40ULL}));
        assert((revoked == std::vector<uint64_t>{10ULL}));
    }

    // 9. Extreme 64-bit boundaries (0 and UINT64_MAX) and retail cited passive IDs settle correctly.
    {
        // Retail passive constants cited in test_player_death.cpp:221-222 and docs/abilities.md
        constexpr uint64_t kMinVal = 0ULL;
        constexpr uint64_t kCourageous = 0x5429e464feb60000ULL;  // Tank_Passive_Courageous
        constexpr uint64_t kMomentum = 0x5429e4d12c9d0652ULL;    // Fighter_Passive_Momentum
        constexpr uint64_t kMaxVal = std::numeric_limits<uint64_t>::max();

        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        const std::set<uint64_t> boundaries{kMinVal, kCourageous, kMomentum, kMaxVal};
        const auto result = settle_passives(false, boundaries, std::set<uint64_t>{}, grant, revoke);
        assert((result == boundaries));
        assert((granted == std::vector<uint64_t>{kMinVal, kCourageous, kMomentum, kMaxVal}));
        assert(revoked.empty());

        // Revoking boundaries leaves an empty set and revokes in ascending order.
        granted.clear();
        const auto cleared = settle_passives(false, std::set<uint64_t>{}, result, grant, revoke);
        assert(cleared.empty());
        assert(granted.empty());
        assert((revoked == std::vector<uint64_t>{kMinVal, kCourageous, kMomentum, kMaxVal}));
    }

    // 10. Large input sets grant, verify idempotence, and partially revoke across hundreds of entries.
    {
        constexpr size_t kTotalEntries = 300;
        std::set<uint64_t> all_entries;
        for (size_t i = 1; i <= kTotalEntries; ++i) {
            all_entries.insert(static_cast<uint64_t>(i));
        }

        size_t grant_count = 0;
        size_t revoke_count = 0;
        const auto grant = [&](uint64_t) { ++grant_count; return true; };
        const auto revoke = [&](uint64_t) { ++revoke_count; };

        // Pass 1: grant all entries
        const auto standing1 = settle_passives(false, all_entries, std::set<uint64_t>{}, grant, revoke);
        assert(standing1.size() == kTotalEntries);
        assert(grant_count == kTotalEntries);
        assert(revoke_count == 0);

        // Pass 2: idempotence check over all entries
        grant_count = 0;
        const auto standing2 = settle_passives(false, all_entries, standing1, grant, revoke);
        assert(standing2.size() == kTotalEntries);
        assert(grant_count == 0);
        assert(revoke_count == 0);

        // Pass 3: keep even entries, revoke odd entries
        std::set<uint64_t> even_entries;
        for (size_t i = 2; i <= kTotalEntries; i += 2) {
            even_entries.insert(static_cast<uint64_t>(i));
        }
        const auto standing3 = settle_passives(false, even_entries, standing2, grant, revoke);
        assert(standing3.size() == kTotalEntries / 2);
        assert((standing3 == even_entries));
        assert(grant_count == 0);
        assert(revoke_count == kTotalEntries / 2);

        // Pass 4: clear all remaining
        revoke_count = 0;
        const auto standing4 = settle_passives(false, std::set<uint64_t>{}, standing3, grant, revoke);
        assert(standing4.empty());
        assert(grant_count == 0);
        assert(revoke_count == kTotalEntries / 2);
    }

    // 11. The full death and revival lifecycle retains standing passives while dead and reconciles upon revive.
    {
        // Retail passive constants cited in test_player_death.cpp:221-222
        constexpr uint64_t kPassiveA = 0x5429e4d12c9d0652ULL; // Fighter_Passive_Momentum
        constexpr uint64_t kPassiveB = 0x5429e464feb60000ULL; // Tank_Passive_Courageous

        std::vector<uint64_t> granted, revoked;
        const auto grant = [&](uint64_t effect) { granted.push_back(effect); return true; };
        const auto revoke = [&](uint64_t effect) { revoked.push_back(effect); };

        // 1. Alive: grant PassiveA
        auto standing = settle_passives(false, std::set<uint64_t>{kPassiveA}, std::set<uint64_t>{}, grant, revoke);
        assert((standing == std::set<uint64_t>{kPassiveA}));
        assert((granted == std::vector<uint64_t>{kPassiveA}));
        assert(revoked.empty());

        // 2. Character dies: PassiveA stands, skill tree change (swap to PassiveB) does not apply while dead
        granted.clear();
        standing = settle_passives(true, std::set<uint64_t>{kPassiveB}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{kPassiveA}));
        assert(granted.empty());
        assert(revoked.empty());

        // 3. Second heartbeat while dead: still nothing moves
        standing = settle_passives(true, std::set<uint64_t>{kPassiveB}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{kPassiveA}));
        assert(granted.empty());
        assert(revoked.empty());

        // 4. Revived: first pass applies the difference (grants PassiveB, revokes PassiveA)
        standing = settle_passives(false, std::set<uint64_t>{kPassiveB}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{kPassiveB}));
        assert((granted == std::vector<uint64_t>{kPassiveB}));
        assert((revoked == std::vector<uint64_t>{kPassiveA}));

        // 5. Subsequent heartbeat alive: stable state
        granted.clear();
        revoked.clear();
        standing = settle_passives(false, std::set<uint64_t>{kPassiveB}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{kPassiveB}));
        assert(granted.empty());
        assert(revoked.empty());
    }

    // settle_set_bonus (#785): when the gear moved on, a standing effect that is still wanted comes off and goes
    // on again, all off before any on, in effect id order; nothing moves on a corpse; a pass that is not stale is
    // settle_passives.
    {
        std::vector<std::string> calls;
        const auto grant = [&](uint64_t effect) { calls.push_back("on " + std::to_string(effect)); return true; };
        const auto revoke = [&](uint64_t effect) { calls.push_back("off " + std::to_string(effect)); };

        auto standing = aoc::net::settle_set_bonus(false, true, {7, 3}, {3, 5}, grant, revoke);
        assert((standing == std::set<uint64_t>{3, 7}));
        assert((calls == std::vector<std::string>{"off 3", "off 5", "on 3", "on 7"}));

        calls.clear();
        standing = aoc::net::settle_set_bonus(false, false, {3, 7}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{3, 7}) && calls.empty());

        standing = aoc::net::settle_set_bonus(true, true, {9}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{3, 7}) && calls.empty());

        standing = aoc::net::settle_set_bonus(false, false, {7, 9}, standing, grant, revoke);
        assert((standing == std::set<uint64_t>{7, 9}));
        assert((calls == std::vector<std::string>{"on 9", "off 3"}));

        // A refused grant is not recorded as standing, so the next pass asks again.
        calls.clear();
        standing = aoc::net::settle_set_bonus(false, true, {7}, standing,
                                              [](uint64_t) { return false; }, revoke);
        assert(standing.empty());
        assert((calls == std::vector<std::string>{"off 7", "off 9"}));
    }

    std::cout << "granted passives: settle_passives tests passed\n";
    return 0;
}
