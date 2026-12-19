// Unit tests for aoc::combat::ZoneExpiryGate, covering the Tank_Aegis
// tick-order race where tick_lingering_zones() runs before drain_pending_hits().
#undef NDEBUG
#include "features/combat/data/zone_expiry_gate.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using aoc::combat::ZoneExpiryGate;

constexpr uint64_t kTankAegis = 0x5429e391ee36001eULL;
constexpr uint64_t kTankIronAura = 0x5429e4710e6d018eULL;
constexpr const char* kAegisExpireIf =
    "GetEffectCount(GetInstigator(),$#3377240744094973029:6064629618864162022$) == 0";

struct FakePendingHit {
    uint64_t ability_id = 0;
    bool on_self = false;
};

}  // namespace

int main() {
    // 1. Tank_Aegis zone waiting on its queued Tank_Aegis_Init self hit must defer expiry.
    {
        const std::vector<ZoneExpiryGate::PendingHitRef> pending{
            {kTankAegis, true},
        };
        assert(ZoneExpiryGate::awaiting_init_hit(kAegisExpireIf, kTankAegis, std::span(pending)));
    }

    // 2. Once Tank_Aegis_Init drains (empty queue), expire_if must evaluate normally
    //    so Tank_Aegis_Cancel or buff expiry consumes the dome immediately.
    {
        const std::vector<ZoneExpiryGate::PendingHitRef> empty;
        assert(!ZoneExpiryGate::awaiting_init_hit(kAegisExpireIf, kTankAegis, std::span(empty)));
    }

    // 3. A queued hit for a different ability or a non-self enemy hit must not defer expiry.
    {
        const std::vector<ZoneExpiryGate::PendingHitRef> unrelated{
            {kTankIronAura, true},
            {kTankAegis, false},
        };
        assert(!ZoneExpiryGate::awaiting_init_hit(kAegisExpireIf, kTankAegis, std::span(unrelated)));
    }

    // 4. Zones without expire_if or with ability_id 0 never defer.
    {
        const std::vector<ZoneExpiryGate::PendingHitRef> pending{
            {kTankAegis, true},
        };
        assert(!ZoneExpiryGate::awaiting_init_hit("", kTankAegis, std::span(pending)));
        assert(!ZoneExpiryGate::awaiting_init_hit(kAegisExpireIf, 0, std::span(pending)));
    }

    // 5. Generic container overload (mirrors ClientState::pending_hits).
    {
        const std::vector<FakePendingHit> pending{
            {kTankIronAura, false},
            {kTankAegis, true},
        };
        assert(ZoneExpiryGate::awaiting_init_hit(kAegisExpireIf, kTankAegis, pending));
    }

    std::cout << "test_zone_expiry_gate: all cases passed\n";
    return 0;
}
