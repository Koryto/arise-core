// impact_landings (abilities/impact_landing.h): what one impact lands on one
// enemy -- the one builder `strike_volume`, `sweep_tick` and `queue_landings`
// share (review of MR !39: three hand-built copies had drifted, only one of
// them applying a held ability's charge).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "abilities/impact_landing.h"
#include <cassert>
#include <iostream>
#include <map>
#include <vector>

using aoc::abilities::ImpactExtra;
using aoc::abilities::ImpactLanding;
using aoc::abilities::ImpactReads;
using aoc::abilities::impact_landings;

namespace {
// Keys 1 deals 100, key 2 deals nothing but lands bare (Blizzard's Chilled
// blow), key 3 deals nothing and does not land, key 5 is Self only.
ImpactReads reads() {
    ImpactReads r;
    r.excludes_enemy = [](int key) { return key == 5; };
    r.damage = [](int key, int projectile) {
        const std::map<int, int32_t> blows{{1, 100}, {6, 40}};
        const auto it = blows.find(key);
        return it == blows.end() ? 0 : it->second + (projectile ? 1 : 0);
    };
    r.lands_bare = [](int key, int) { return key == 2; };
    return r;
}
}

int main() {
    // The key's own blow, priced for the projectile it rides.
    {
        const auto out = impact_landings(1, 0, {}, reads());
        assert(out.size() == 1 && out[0].key == 1 && out[0].damage == 100 && !out[0].bare && !out[0].extra_hit);
        const auto thrown = impact_landings(1, 7, {}, reads());
        assert(thrown.size() == 1 && thrown[0].projectile == 7 && thrown[0].damage == 101);
    }
    // No blow: lands bare where its record asks for that, not at all otherwise.
    {
        const auto chilled = impact_landings(2, 0, {}, reads());
        assert(chilled.size() == 1 && chilled[0].bare && chilled[0].damage == 0);
        assert(impact_landings(3, 0, {}, reads()).empty());
    }
    // A key for Self or nobody lands nothing on the enemy -- but the extra
    // keys the same notify fires at it still land.
    {
        const std::vector<ImpactExtra> extras{{6, true, 0xA6}, {7, false, 0xA7}};
        const auto out = impact_landings(5, 0, extras, reads());
        assert(out.size() == 2);
        assert(out[0].key == 6 && out[0].damage == 40 && !out[0].bare && out[0].extra_hit == 0xA6);
        assert(out[1].key == 7 && out[1].damage == 0 && out[1].bare && out[1].extra_hit == 0xA7);
    }
    // WeaponCombo damage is evaluated at impact. A legacy estimate
    // of zero must neither discard the real Health hit nor mark it bare.
    {
        auto native = reads();
        native.damage = [](int, int) { return 0; };
        assert(impact_landings(1, 0, {}, native).empty());
        native.damage_at_landing = [](int key, int projectile, uint64_t extra) {
            return (key == 1 && projectile == 7 && !extra) || extra == 0xA6;
        };
        const auto out = impact_landings(1, 7, {{6, true, 0xA6}, {7, false, 0xA7}}, native);
        assert(out.size() == 3 && out[0].projectile == 7 && out[0].damage == 0 && !out[0].bare);
        assert(out[1].extra_hit == 0xA6 && out[1].damage == 0 && !out[1].bare);
        assert(out[2].extra_hit == 0xA7 && out[2].bare);
        // Exact projectile/record identity still matters; no new fallback link.
        assert(impact_landings(1, 8, {}, native).empty());
        assert(impact_landings(5, 7, {}, native).empty());
    }
    // A held ability is queued at full charge: its record's (1.0, 3.0) makes
    // 100 into 300, and a bare landing into 1 -- the release scales it back
    // down. Only the key's own landing; an extra key is not charged.
    {
        auto charged = reads();
        charged.full_charge = std::pair<double, double>{1.0, 3.0};
        const std::vector<ImpactExtra> extras{{6, true, 0xA6}};
        const auto out = impact_landings(1, 0, extras, charged);
        assert(out.size() == 2 && out[0].damage == 300 && out[1].damage == 40);
        const auto bare = impact_landings(2, 0, {}, charged);
        assert(bare.size() == 1 && bare[0].damage == 1 && bare[0].bare);
        // Not charged: the same impact with no full charge given is unscaled.
        assert(impact_landings(1, 0, {}, reads())[0].damage == 100);
    }
    std::cout << "test_impact_landing: ok\n";
    return 0;
}
