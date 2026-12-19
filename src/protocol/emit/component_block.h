#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/floating_text_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

// PersistentLevel: the constant every static-actor open on this wire uses
// (npc_emitter.cpp:247, net/bootstrap/netguid_allocator.h:65) -- duplicated
// here rather than included: `protocol/` does not depend on `net/`.
inline constexpr uint64_t kPersistentLevelGuid = 16442478405498561049ULL;

// SerializeNewActor: actor/archetype/level GUIDs, then the location as a
// quantized vector at scale 10 (0.1 cm units, header 88/89 = 0x40|24 or
// 0x40|25 depending on magnitude -- FloatingTextCodec::write_quantized_vector
// picks the natural width). Scale and velocity are never sent -- every
// static-actor open this wire has shown ships both "has" flags zero
// (docs/gathering-wire.md "AIntrepidStateIFA open", "Loot piles across all
// captures"). `archetype` is the open's own CDO NetGUID -- the one thing
// that differs between an AIntrepidStateIFA open and an ALootPile open,
// which is why this moved out of FoliageStateIfaCodec (formerly hardcoded
// to its own CDO) into a free function both share.
//
// `rotation_pyr_deg`, when set, writes bHasRotation=1 and the pitch/yaw/roll
// as `FRotator::SerializeCompressedShort` -- a flag bit per axis, the 16-bit
// angle only when it is not zero (the same shape MountLinkCodec's own
// `write_compressed_rotation` already writes for a mount's heading). No
// static-actor open evidenced so far carries one (default nullopt, unchanged
// bHasRotation=0) -- the first and only evidence a NewActor block ever sends
// a rotation is the retail `PlayerLootPile` dormancy reopen, yaw 151.8deg
// (`captured_playerlootpile_reopen_pkt72.meta.txt` [384,487),
// docs/gathering-wire.md "Destroying a dormant actor").
void new_actor(BunchWriter& out, const FIntrepidNetworkGUID& actor, uint64_t archetype,
               double x_cm, double y_cm, double z_cm,
               std::optional<std::array<double, 3>> rotation_pyr_deg = std::nullopt);

// One content block addressed to a subobject: the header
// CharacterReplicationCodec's identity/appearance/stat components,
// HeldItemsReplicationCodec and FoliageGatheringCodec all write. Kept in its
// own header with no dependency on any of them, because two of those codecs
// call each other (CharacterReplicationCodec::pawn_components calls
// HeldItemsReplicationCodec::component) and a shared helper living inside
// either one would make the other's include a cycle.
// ExperienceReplicationCodec and ClassIdentityCodec keep their own copy of
// this header for now -- not migrated in this change.
//
// `guid` is this server's own allocation for every production caller, so
// `server_id`/`randomizer` default to the zero every bootstrap-exported
// subobject already carries; a captured live subobject
// (FoliageGatheringCodec's fixtures, docs/gathering-wire.md) needs its own
// non-zero pair to reproduce retail's bytes bit for bit.
void append_component_block(BunchWriter& out, const BunchWriter& body, uint64_t guid, bool rep_layout,
                            uint32_t server_id = 0, uint32_t randomizer = 0);

// A sub-object the bunch is introducing for the first time rather than one
// already known through a stably named export: no `bStablyNamed`/`bDestroyed`
// shortcut, instead the sub-object's own class GUID and an "outer is the
// actor" flag. `AIntrepidStateIFA`'s `IntrepidFoliageStateComponent` blocks
// write this shape -- distinct enough from the stably-named one above (two
// more fields between the GUID and the length) that forcing it through
// `append_component_block` would need more parameters than it would save
// (docs/gathering-wire.md "AIntrepidStateIFA open";
// src/protocol/tools/reference wire vector [2479,2756)).
//
// `rep_layout` defaults to true (every IFA component carries one); a
// LootPile's LootContainer sub-object sends `has_rep 0` instead -- the whole
// block is 261 header bits + an 8-bit SIP(0) (no payload), 269 total, bit for
// bit against captured_lootpile_open_pkt911.meta.txt [2195,2464)
// (docs/gathering-wire.md "Loot piles across all captures").
void append_dynamic_component_block(BunchWriter& out, const BunchWriter& body,
                                    const FIntrepidNetworkGUID& guid,
                                    const FIntrepidNetworkGUID& class_guid,
                                    bool rep_layout = true);
}
