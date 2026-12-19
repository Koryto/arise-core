// Unit tests for aoc::abilities::NpcSightPolicy.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_sight_policy.h"

#include <cassert>
#include <cstdio>

int main() {
    using namespace aoc::abilities;

    // 1. Explicit ability_los_at_use always requires LOS regardless of chase or landings.
    {
        NpcSwing swing;
        assert(NpcSightPolicy::requires_los_to_cast(true, false, swing));
        assert(NpcSightPolicy::requires_los_to_cast(true, true, swing));
    }

    // 2. Caster spell with los_at_use=false, chase check_los_at_arrival=true, and
    //    offensive landing line_of_sight=true (e.g. ChainShock, ArcaneBolt) requires LOS.
    {
        NpcSwing chain_shock;
        chain_shock.ability = "ClayDunzenkell_Mage_ChainShock";
        NpcSwingLanding hit;
        hit.kind = NpcLandingKind::Damage;
        hit.line_of_sight = true;
        chain_shock.landings.push_back(hit);

        assert(NpcSightPolicy::requires_los_to_cast(false, true, chain_shock));
        // If chase does not check LOS at arrival, preserve existing behavior.
        assert(!NpcSightPolicy::requires_los_to_cast(false, false, chain_shock));
    }

    // 3. Self-only buffs and offensive swings without landing LOS do not force LOS at cast.
    {
        NpcSwing self_buff;
        NpcSwingLanding self_hit;
        self_hit.kind = NpcLandingKind::Self;
        self_hit.line_of_sight = true;
        self_buff.landings.push_back(self_hit);
        assert(!NpcSightPolicy::requires_los_to_cast(false, true, self_buff));

        NpcSwing melee;
        NpcSwingLanding bite;
        bite.kind = NpcLandingKind::Damage;
        bite.line_of_sight = false;
        melee.landings.push_back(bite);
        assert(!NpcSightPolicy::requires_los_to_cast(false, true, melee));
    }

    std::puts("test_npc_sight_policy: ok");
    return 0;
}
