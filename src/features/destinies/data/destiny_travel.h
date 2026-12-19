#pragma once
// Whether a change of the zone of influence is a travel for the Destinies' "Travel to Another Settlement" (InitiateAdventuring,
// +1000 Adventuring; EventNotification EnteringNewNode, docs/destinies.md "Stage 2").
//
// Issue #209: new characters were at Adventuring level 2 before their first goblin, so the level-1-only goblin ration never dropped. The area
// map paints the zones with gaps, and the gap is zone 0: a character that first stood in the gap and then walked into the Ruins of Aela, or
// that left the Ruins into the gap and came back, was paid the 1000 XP without leaving its settlement. Live, 2026-10-23: HikerHeals entered
// Verra_RVR_StartingArea_RuinsOfAela at 16:26:07, was paid Travel at 16:29:37 and killed goblins in the Ruins again at 16:29:43.
// Retail raises EPlayerEventNotifyType::EnteringNewNode (docs/client type layout client type layout); its exact rule is in no dump, so this
// is the reading the evidence supports: a step from one real zone into another.
#include <cstdint>

namespace aoc::destinies {

/// One step of the character's zone of influence. `last_zoi` is the last NON-ZERO zone it stood in (0 until it has stood in one), `zoi` the zone
/// of this position (0 in a gap). Returns true when the step is a travel: a non-zero zone that differs from a non-zero `last_zoi`. Zone 0 never
/// counts and never overwrites `last_zoi`, so Z -> 0 -> Z is not a travel and the first zone after a login is not either.
inline bool zone_step(uint64_t& last_zoi, uint64_t zoi) {
    if (zoi == 0) return false;
    const bool travelled = last_zoi != 0 && last_zoi != zoi;
    last_zoi = zoi;
    return travelled;
}

}  // namespace aoc::destinies
