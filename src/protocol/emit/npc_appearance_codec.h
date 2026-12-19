#pragma once
#include "protocol/emit/appearance_replication_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "world/appearance.h"
#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {
// `UNPCAppearanceComponent::NPCAppearanceId`, the record a modular NPC's body
// is assembled from (docs/re/npc-appearance.md).
//
// A goblin carries its mesh on its own Blueprint and needs none of this. A
// bandit, a cultist or a node guard does not: it is a modular player-race
// character, and without this it arrives as a nameplate over nothing, which
// the client reports as "Character customization serialized with no base".
//
// The client holds every `NPCAppearanceRecord` in its own design data and has
// `OnRep_NPCAppearanceId` and `InitNPCAppearances`, so the record itself never
// travels. Only its id does, and the Blueprint carries only the Guid --
// `Guard_Soldier_C` has `NPCAppearanceRecordId = { Guid: ... }` with no TypeId
// -- so the client resolves it from the guid alone and only that leaf is sent.
class NpcAppearanceCodec {
public:
    // Handles count the REPLICATED properties of the whole chain, which the
    // mappings do not distinguish. Reasoning from the anchors the player's
    // codec already established puts this at 9 or 10, the difference being
    // whether `bForceHideHeldItems` replicates:
    //
    //   1 bReplicates  2 bIsActive  3 AppearanceIDs  4-6 RaceGenderAppearanceId
    //   7 CharacterCustomization  [8 bForceHideHeldItems?]  bIsSimpleNPC
    //   then NPCAppearanceId's Guid, TypeId and Name
    //
    // The client settles it rather than any further reading: a wrong handle
    // comes back as "Invalid replicated field", which is how handle 6 was
    // ruled out for AppearanceIDs.
    static constexpr uint32_t kAppearanceGuid = 9;
    // The id spends three handles on Guid, TypeId and Name, so the property
    // after it starts at 12. What the client knows an NPC's definition by is
    // its PopulationAssetRecord, which the population data carries per
    // instance as `source.asset_guid`.
    static constexpr uint32_t kDefinitionGuid = 12;

    // The gear an NPC wears is not in the appearance record's own id: it sits
    // two records further in, in the outfit, and travels as `AppearanceIDs`
    // -- the same array and the same handle 3 that dresses a player
    // (docs/equipment-appearance-wire.md). Without it the client assembles
    // the body and leaves it bare, which is what the placeholder was.
    // Handles ascend across one stream, so the array goes first.
    // With a `look` the stream is retail's, bit for bit: AppearanceIDs, the
    // shared appearance guid (handle 4), the customization (handle 7), then the
    // NPCAppearanceId (`handle`) with `record_guid`, the record of the actor that
    // wears the look, and no definition guid. Retail's streams end that way: all
    // 59 NPCAppearanceComponents of fixtures/reference trace end SIP 9, a catalog
    // record and SIP 0, and 64 of the 65 captures in design/npc-appearances.json
    // name the row that holds them (the Citizenship Manager's, tank_dying
    // pkt2930, among them; the 65th, Node_Guard_M's, is a pcap id with its high
    // bytes mangled). The client builds the body of that record
    // (docs/re/npc-appearance.md, "The record behind the look"), so a look cut
    // out of another actor's stream must not carry the other actor's record.
    static BunchWriter properties(uint64_t record_guid, uint64_t definition_guid = 0,
                                  const std::vector<world::AppearanceEntry>& gear = {},
                                  uint32_t handle = kAppearanceGuid,
                                  const world::NpcLook* look = nullptr);
};
}
