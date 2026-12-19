#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_customization_codec.h"
#include "world/appearance.h"
#include <optional>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {
// CL439850 BaseModularAppearanceComponent.AppearanceIDs, replicated to the
// Pawn's CharacterAppearanceComponent. Wire evidence: docs/equipment-appearance-wire.md.
class AppearanceReplicationCodec {
public:
    // Counted from the CL439850 class registrations: UActorComponent
    // bReplicates=1, bIsActive=2, UIntrepidRepKeyComponent registers no
    // properties, then AppearanceIDs=3 as the first UBaseModularAppearance
    // property. Handle 6 was rejected live ("Invalid replicated field").
    static constexpr uint32_t kAppearanceIds = 3;
    static constexpr uint32_t kSharedAppearanceGuid = 4, kSharedAppearanceType = 5;

    // FRepLayout::ReceiveProperties_r (protocol-ref) for a dynamic array:
    //   packed handle, raw uint16 count, then per element the nested handle
    //   (element index + 1, since FAppearanceId is one native-serialized
    //   command) and FAppearanceId::NetSerialize (protocol-ref), then the
    //   packed 0 array terminator and the packed 0 end of the stream.
    // `customization` travels as the second command, handle 7, when the
    // character's creation blob has been read (docs/character-customization-wire.md).
    // The array itself, without the stream framing, because a modular NPC
    // wears its gear through the same property on the same component chain
    // (protocol/emit/npc_appearance_codec.h) and only the handles around it
    // differ.
    static void write_appearance_ids(BunchWriter& out,
                                     const std::vector<world::AppearanceEntry>& entries,
                                     uint32_t handle = kAppearanceIds);

    static BunchWriter properties(const std::vector<world::AppearanceEntry>& entries,
                                  const world::CharacterCustomization* customization = nullptr,
                                  uint32_t handle = kAppearanceIds);
};
}