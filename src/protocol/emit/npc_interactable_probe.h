// ============================================================================
//  protocol/emit/npc_interactable_probe.h
//
//  The UInteractableComponent content-block PAYLOAD of a retail vendor NPC
//  open, kept whole because most of it (two 417-bit custom-delta FastMap
//  fields carrying a persistent FGuid, and an InputEffectStatuses array) is
//  not something this server can write from scratch yet.
//
//  Source: src/protocol/tools/reference wire vector/.meta.txt
//  -- "Riverlands BIRD-Type Raven.pcap" (Lance), pkt_idx 1145+1146, ch 37,
//  the "Caravan Master" vendor NPC's own actor open. Class UInteractableComponent,
//  class NetGUID 8542084888825683641/0/0 (LootPileCodec::kInteractableComponentClassGuid),
//  export path "InteractableComponent". The fixture's own sub-object GUID
//  (actor+22 in that capture's own numbering) is NOT reproduced here -- the
//  hunting-carcass IC (monster_population.inl / npc_emitter.cpp) rebases
//  the block header to this server's own actor+24 (`NpcEmitter::mint`,
//  npc_emitter.cpp: `g.collision_cylinder = {block.base + 22, ...}` already
//  claims +22) and this server's own IC class export (LootPileCodec::
//  interactable_component_export()); the payload -- everything after the
//  block header's own SIP length -- is the captured bytes, except h5
//  ComponentDefId.Guid at payload-relative [226,290) and h14
//  [0].PlayerInteractDefinition.Guid at [322,386), which
//  `build_monster_payload` overwrites per creature (npc_emitter.cpp:481-482).
//  `build_monster_payload` further transforms this payload: it drops the h3
//  InputEffectStatuses block below (payload-relative [1,218)) and
//  overwrites the two custom-delta FastMap FGuids ([759,887) and
//  [1196,1324)) with the opening connection's own character GUID, when one
//  is passed (docs/gathering-wire.md "Hunting carcass", live-verified
//  2026-09-24).
//
//  captured_npc_ic_vendor_lraven_pkt1145.meta.txt's own bit map:
//    [0,130)   sub-object guid (not used here -- rebased)
//    [130,132) bStablyNamed/bDestroy (not used here -- rebased)
//    [132,260) class guid (not used here -- rebased)
//    [260,261) actorIsOuter (not used here -- rebased)
//    [261,277) SIP 1356 (not used here -- recomputed from body.bit_pos())
//    [277,1633) the payload below, 1356 bits, starting with the same
//               "cks 0" (checksums disabled) bit every other codec's own
//               dynamic-component body starts with
//               (protocol/emit/loot_pile_codec.h's own interactable_component()).
//
//  What it carries (captured_npc_ic_vendor_lraven_pkt1145.meta.txt has the
//  full handle table): h3 InputEffectStatuses (one entry), h5
//  ComponentDefId.Guid, h14 InteractionInputData (one entry), h15
//  CurrentInputStates[0..3] = 1 (PublicInteraction, all four), then two
//  custom-delta FastMap fields (9 and 10) carrying the same persistent FGuid
//  ae71f475-02bb4a31-871da7f6-c3ddbd26 twice -- possibly the viewer's own
//  character, unverified.
// ============================================================================
#pragma once
#include <cstddef>
#include <cstdint>

namespace aoc { namespace protocol { namespace emit {

/// The payload, 170 bytes holding 1356 valid bits (LSB-first), 4 zero pad
/// bits in the last byte. Pass to `BunchWriter::write_bit_range(kNpc
/// InteractableProbePayload, 0, kNpcInteractableProbePayloadBits)` to build
/// the dynamic component's body verbatim.
inline constexpr std::uint8_t kNpcInteractableProbePayload[] = {
    0x0c, 0x08, 0x00, 0x04, 0x08, 0x00, 0x00, 0xf0, 0x09, 0x1a, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x28, 0xb0, 0x03, 0x44, 0xb9, 0xd3, 0xa1, 0xa7, 0x50,
    0x71, 0x10, 0x00, 0x30, 0x1c, 0x00, 0x6c, 0x7c, 0xd6, 0xa0, 0xa7, 0x50,
    0x01, 0x78, 0x10, 0x00, 0x08, 0x84, 0x42, 0x48, 0x84, 0x46, 0x00, 0x00,
    0xe4, 0x90, 0xc1, 0x48, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0xb5, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x3a,
    0xfa, 0x38, 0xd7, 0x18, 0xa5, 0x5d, 0x01, 0xfb, 0xd3, 0x8e, 0x43, 0x93,
    0xde, 0xee, 0xe1, 0x00, 0x00, 0x00, 0x00, 0x1d, 0x32, 0x18, 0x49, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00,
    0x00, 0xa0, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x10, 0x00, 0x00, 0x00, 0x50, 0x47, 0x1f, 0xe7, 0x1a, 0xa3, 0xb4,
    0x2b, 0x60, 0x7f, 0xda, 0x71, 0x68, 0xd2, 0xdb, 0x3d, 0x1c, 0x00, 0x00,
    0x00, 0x00,
};
inline constexpr std::size_t kNpcInteractableProbePayloadBits = 1356;

}}}  // namespace aoc::protocol::emit
