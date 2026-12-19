#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "world/appearance.h"
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {
// CL439850 UPlayerInfo.HeldItems, an FFastMapHelper (FastArray delta) of
// EEquipSlot -> FRepHeldItemAppearance. Wire evidence: docs/held-items-wire.md.
class HeldItemsReplicationCodec {
public:
    // FClassNetCache of UPlayerInfo, counted like ULevelingComponent's
    // verified ExperienceFastMap (field 2, max 11): UActorComponent
    // bReplicates/bIsActive = 0-1, UCharacterInfo 15 properties = 2-16,
    // UPlayerInfo properties from 17, HeldItems is its 12th = 28; 38 fields
    // and no net functions in the chain give the maximum 39.
    static constexpr uint32_t kFieldIndex = 28, kFieldMax = 39;
    static constexpr int kEquipSlotBits = 7; // CeilLogTwo(EEquipSlot::cCount == 83)

    static BunchWriter component(const std::vector<world::HeldItemEntry>& entries, uint64_t guid,
                                 uint32_t array_key);
    // The custom-delta field alone ([SerializeInt(28, 39)][SIP payload bits][legacy bit][delta]), without any block
    // addressing: what `component` wraps, and what an open of a dynamic actor appends to the property stream of
    // its BaseCharacterInfo block, whose component carries a server id and randomizer of its own
    // (docs/held-items-wire.md "Stream"; docs/game/re/other-player-layout.json `detail`: custom delta 28 after the
    // stream).
    static BunchWriter fields(const std::vector<world::HeldItemEntry>& entries, uint32_t array_key);
};
}
