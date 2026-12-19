// The default member initializers of ImpactLanding::bare and
// ImpactExtra::damages, which the module masks behind its fully spelled out
// push_backs and a caller relying on the defaults is what observes them.
#include "abilities/impact_landing.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <vector>

using aoc::abilities::ImpactExtra;
using aoc::abilities::ImpactLanding;
using aoc::abilities::ImpactReads;
using aoc::abilities::impact_landings;

namespace {
// A blow under keys 1 (100), 6 (40) and 7 (15); key 2 deals nothing but lands
// bare; key 5 is Self only. Distinct key numbering from the module's own test,
// which never leaves a field of ImpactExtra to its default.
ImpactReads reads() {
    ImpactReads r;
    r.excludes_enemy = [](int key) { return key == 5; };
    r.damage = [](int key, int projectile) {
        const std::map<int, int32_t> blows{{1, 100}, {6, 40}, {7, 15}};
        const auto it = blows.find(key);
        return it == blows.end() ? 0 : it->second + (projectile ? 1 : 0);
    };
    r.lands_bare = [](int key, int) { return key == 2; };
    return r;
}
}  // namespace

int main() {
    // A default-constructed landing moves nothing's stat mod, so `bare` is
    // false -- the header declares `bool bare = false;`, and the module
    // supplies the field explicitly everywhere, leaving the default to a
    // caller that spells out only the fields it knows.
    {
        ImpactLanding fresh;
        assert(fresh.key == 0 && fresh.projectile == 0 && fresh.damage == 0);
        assert(!fresh.bare);
        assert(fresh.extra_hit == 0);

        // Brace elision stops before `bare`: the same default, the same false.
        const ImpactLanding partial{1, 0, 100};
        assert(partial.key == 1 && partial.projectile == 0 && partial.damage == 100);
        assert(!partial.bare);
        assert(partial.extra_hit == 0);
    }
    // An extra key whose `damages` is left to the header's `= false` is one the
    // damage export reads no blow under, even when the record does hold one
    // under that key: the builder skips the read and lands it moving nothing.
    {
        ImpactExtra dazed;
        dazed.key = 6;             // reads().damage(6, 0) would be 40
        dazed.record_id = 0xA6;
        assert(!dazed.damages);

        const std::vector<ImpactExtra> extras{dazed};
        const auto out = impact_landings(1, 0, extras, reads());
        assert(out.size() == 2);
        assert(out[1].key == 6 && out[1].projectile == 0);
        // blow = extra.damages ? reads.damage(key, 0) : 0  ->  0
        assert(out[1].damage == 0);
        // bare = blow <= 0  ->  true
        assert(out[1].bare);
        assert(out[1].extra_hit == 0xA6);
    }
    // The same default on a key with a smaller blow under it, priced for
    // projectile 0: still no blow read, so still damage 0 and bare.
    {
        ImpactExtra recursed;
        recursed.key = 7;          // reads().damage(7, 0) would be 15
        recursed.record_id = 0xA7;
        assert(!recursed.damages);

        const std::vector<ImpactExtra> extras{recursed};
        const auto out = impact_landings(1, 0, extras, reads());
        assert(out.size() == 2);
        assert(out[1].key == 7 && out[1].projectile == 0);
        assert(out[1].damage == 0);
        assert(out[1].bare);
        assert(out[1].extra_hit == 0xA7);
    }
    // The default holds for an extra whose key the notify fires alongside a
    // charged impact, and the key's own landing above it is unaffected: the
    // charge scales out[0] only, and leaves the defaulted extra's landing at
    // the no-blow pair.
    {
        auto charged = reads();
        charged.full_charge = std::pair<double, double>{1.0, 3.0};

        ImpactExtra echoed;
        echoed.key = 6;           // reads().damage(6, 0) would be 40, uncharged
        echoed.record_id = 0xA6;
        assert(!echoed.damages);

        const std::vector<ImpactExtra> extras{echoed};
        const auto out = impact_landings(1, 0, extras, charged);
        assert(out.size() == 2);
        assert(out[0].key == 1 && out[0].damage == 300 && !out[0].bare);
        assert(out[1].key == 6 && out[1].damage == 0 && out[1].bare);
    }
    // A defaulted extra under a key that its own record rules out still lands:
    // `damages` decides only whether a blow is read, and its default is the
    // "no blow" one, so the landing is the same moving-nothing one.
    {
        ImpactExtra self_only;
        self_only.key = 5;        // excludes_enemy(5) -> true
        self_only.record_id = 0xA5;
        assert(!self_only.damages);

        const std::vector<ImpactExtra> extras{self_only};
        const auto out = impact_landings(5, 0, extras, reads());
        assert(out.size() == 1);
        assert(out[0].key == 5 && out[0].projectile == 0);
        assert(out[0].damage == 0);
        assert(out[0].bare);
        assert(out[0].extra_hit == 0xA5);
    }
    std::cout << "test_impact_landing_edges: ok\n";
    return 0;
}
