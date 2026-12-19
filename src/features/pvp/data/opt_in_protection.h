#pragma once
// PvP opt-in protection: who is protected, and what takes the protection away (docs/pvp-flag.md, "Opt-in protection").
//
// RETAIL, read from the client (CL439850):
//  - APlayerCharacter::HasPVPOptInProtection protocol-ref (vtable slot 0xD10): false while CombatInfo's bInPVPCombat
//    (+0x145, protocol-ref) or while the pawn holds the Combatant or the Corrupted alignment (protocol-ref / protocol-ref);
//    true while PlayerCombatInfo.bForcePVPOptInProtection (+0x430, a GM switch, not modelled); false while the stats
//    component's bRemovePVPOptInProtection (+0x846, protocol-ref); true while bHasPVPOptInProtection (+0x845,
//    protocol-ref: a held effect with bGrantsPVPOptInProtection, FEffectRecordBase +0x111, UpdateHasPVPOptInProtection
//    protocol-ref); else level <= GameSettings.PVP.OptInProtectionLevel (+0x308, 10).
//  - UAoCStatsComponent::UpdateHasPVPOptInProtectionRemoved protocol-ref, on the authority only, sets
//    bRemovePVPOptInProtection when the owner's MountablePet (CharacterSecondaryInfo +0x140) carries the character type
//    tag `Mount.Ground.Mule` (CharacterTypeTags +0x1098; the FName at protocol-ref, built at protocol-ref from
//    "Mount.Ground.Mule"), or when equipment slot 0x35 (53, CargoHold) holds an item (protocol-ref), or when a third
//    predicate holds that the client build folds to `return false` (protocol-ref): server-only, not known.
//  - The client draws the protection's buff, General_PVPOptInProtection (CombatConfig PvpOptInProtectionEffectId,
//    0x5429e7336d530000), itself whenever HasPVPOptInProtection is true and no granting effect stands (protocol-ref), so
//    the server sends no buff: the replicated bRemovePVPOptInProtection is what takes it away.
//
// OURS (labelled, docs/pvp-flag.md):
//  - The re-grant delay: the removal stands for `AOC_PVP_PROTECTION_REGRANT_SECONDS` after the last removing condition
//    ended (players' account of retail: the buff came back "a couple minutes" after the crate was put away; no value is
//    in the data).
//  - The zone rule, off unless `AOC_PVP_PROTECTION_ZONE_RULE=1`: protection only in a ZOI whose
//    bAllowPVPOptInProtection (FZOIRecordBase +0xF1) is true. No reader of the field was found in the client, and a
//    protocol observations shows a level 23 player in Verra_RVR_Node_Joeva (which does not allow it) with the bit clear.
#include <array>
#include <chrono>
#include <cstdint>
#include <algorithm>

namespace aoc::pvp {

struct OptInProtectionTarget {
    bool in_pvp_combat = false;
    bool combatant = false;
    bool corrupted = false;
    bool removed = false;           // bRemovePVPOptInProtection
    bool granting_effect = false;   // bHasPVPOptInProtection: a held effect with grants_pvp_opt_in_protection
    uint32_t level = 0;
    int protection_level = 0;       // GameSettings.PVP.OptInProtectionLevel
};

/// HasPVPOptInProtection protocol-ref, in its order (bForcePVPOptInProtection is not modelled).
constexpr bool has_opt_in_protection(const OptInProtectionTarget& t) {
    if (t.in_pvp_combat || t.combatant || t.corrupted) return false;
    if (t.removed) return false;
    if (t.granting_effect) return true;
    return t.level <= static_cast<uint32_t>(std::max(0, t.protection_level));
}

/// bRemovePVPOptInProtection over time: set while a removing condition holds, and for `delay` after it ended (OURS).
class OptInRemoval {
public:
    using Clock = std::chrono::steady_clock;
    bool update(bool holds, Clock::time_point now, Clock::duration delay) {
        if (holds) until_ = now + delay;
        removed_ = holds || now < until_;
        return removed_;
    }
    bool removed() const { return removed_; }

private:
    Clock::time_point until_{};
    bool removed_ = false;
};

/// The ZOIs whose bAllowPVPOptInProtection is true: CacheDB t363 FZOIRecord (CL439850), 10 of 78 rows, read with
/// design generator's read_table. All 104 t226 FPOIRecord rows have it false.
inline constexpr std::array<uint64_t, 10> kOptInProtectionZois = {
    0x5429e40f31610001ULL,  // Verra_RVR_StartingArea_RuinsOfAela
    0x5429e720d4750000ULL,  // Verra_RVR_StartingArea_Samia
    0x5429e82c9b990000ULL,  // Verra_ANV_StartingArea_Dunir
    0x5429e82cb0850003ULL,  // Verra_ANV_StartingArea_Nikua
    0x5429e835cc780000ULL,  // Verra_ANV_StartingArea_DivineGate
    0x5429e842be386244ULL,  // Narrative_Benchmark_ZOI
    0x5429e8f8ef810000ULL,  // Verra_ANV_StartingArea_Nikua_ArtisanPOI
    0x5429e8f8f26f0001ULL,  // Verra_ANV_StartingArea_Dunir_ArtisanPOI
    0x5429e8f8f91b0002ULL,  // Verra_RVR_StartingArea_RuinsOfAela_ArtisanPOI
    0x5429e8f9011a0003ULL,  // Verra_RVR_StartingArea_Samia_ArtisanPOI
};

constexpr bool zone_allows_opt_in_protection(uint64_t zoi_id) {
    return std::find(kOptInProtectionZois.begin(), kOptInProtectionZois.end(), zoi_id) != kOptInProtectionZois.end();
}

}  // namespace aoc::pvp
