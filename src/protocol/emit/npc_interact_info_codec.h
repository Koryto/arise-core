#pragma once
// ============================================================================
//  protocol/emit/npc_interact_info_codec.h
//
//  An NPC's InteractInfo, the UNPCSecondaryInfo sub-object at actor+8, as
//  retail's vendors open it. Every retail vendor open in the Raven capture
//  (pkt1145 Caravan Master, 1197 Harbor Commodity Vendor, 1226 Sportfishing
//  Vendor, 1240 Harbor Master) sends exactly three handles, 289 bits
//  (design generator):
//
//    [0]          no checksum
//    [SIP 28]     AppearanceComponent: an object reference, 128 bits -- the
//                 NPCAppearanceComponent the same open creates (pkt1197:
//                 1880/59/2440740779, actor+232)
//    [SIP 34]     PopInstanceId, u64: the population record (t230), for the
//                 Harbor vendor Node_Vendor_HarborCommodities
//    [SIP 35]     PopAssetId, u64: the population asset (t229),
//                 Kaelar_Male_Merchant 0x5429e51976d601f8
//    [SIP 0]
//
//  Bit for bit against pkt1197's (design generator/
//  harbor_commodity_vendor_interactinfo_raven_pkt1197_289b.bits,
//  test_npc_interactable_codec). This server's creatures bind it empty
//  (NpcEmitter::build_monster_payload); the trader's "retail" IC variants
//  send it filled (world/trader_interactable.h), the client feeding the
//  population context into the predicates it evaluates.
//
//  Retail's service vendors that stand at an ExactLocation spawn send one
//  handle more, before the appearance component (docs/trading.md
//  "Vendors"; EmberSpring pkt1069, TextileMill Weaving vendor, 298 bits):
//
//    [SIP 27][1 bit]  bExactLocationSpawn, true
//
//  The reagent vendors send it for their ExactLocation rows, and leave it
//  out for the SnapToGround ones as the class default has it.
//
//  Retail's quest givers send the voice they speak in between the two
//  (fixtures/reference trace pkt207, Gatewatcher Bronsen, 361 bits;
//  docs/starter-quests.md):
//
//    [SIP 33]     VoiceId, u64: the t343 voice (Brandy_Sky)
//
//  A villager's also carries what it idles in, between the appearance
//  component and the voice (fixtures/reference trace pkt140, Nora Vess,
//  446 bits; pkt146, Sunfire Asim, 311 bits; pkt24, an unnamed villager,
//  374 bits; docs/npc-interaction-vendor-quest.md, "What retail's
//  InteractInfo holds on the nine captured starter-area opens"):
//
//    [SIP 31]     EmoteAnimationInfoGuid, u64: the emote the character plays
//    [SIP 32]     IdleAnimation, ECharacterIdle in 5 bits
//
//  The two are independent: pkt146 sends h32 (16, Wounded_Lying) with no h31,
//  and pkt207 neither. A value of zero is the class default (ECharacterIdle
//  None is 0), so zero is left out.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// What an NPC's InteractInfo says besides its appearance component. A zero
/// field is not sent (exact_location_spawn false, the class default).
struct NpcInteractInfo {
    /// PopInstanceId (h34) and PopAssetId (h35), the population record and
    /// asset the character stands for.
    uint64_t pop_instance = 0, pop_asset = 0;
    /// bExactLocationSpawn (h27), which retail's service vendors at an
    /// ExactLocation spawn send true.
    bool exact_location_spawn = false;
    /// VoiceId (h33), the t343 voice a quest giver speaks in.
    uint64_t voice = 0;
    /// EmoteAnimationInfoGuid (h31), the emote a villager idles in.
    uint64_t emote_anim = 0;
    /// IdleAnimation (h32), an ECharacterIdle value (client type layout
    /// client type layout: None 0 .. NumValues 0x1E).
    /// Only the low five bits are written; a caller keeps it below 0x1E.
    uint8_t idle_anim = 0;
};

class NpcInteractInfoCodec {
public:
    // client type layout, in
    // the order the UNPCSecondaryInfo's Net fields are declared.
    static constexpr uint64_t kExactLocationSpawn = 27, kAppearanceComponent = 28, kEmoteAnimation = 31,
                              kIdleAnimation = 32, kVoiceId = 33, kPopInstanceId = 34, kPopAssetId = 35;
    /// ECharacterIdle has NumValues 0x1E, so CeilLogTwo(0x1E) = 5 bits
    /// (client type layout; docs/abilities.md "An enum
    /// parameter is CeilLogTwo wide"; pkt140's block adds up only with 5:
    /// 1 + 136 + 72 + 13 + 3 x 72 + 8 = 446).
    static constexpr int kIdleAnimationBits = 5;

    /// The property stream. No appearance component (a creature that
    /// carries its own mesh) leaves h28 out; `exact_location_spawn` sends
    /// h27 true; a voice sends h33; an emote sends h31 and an idle animation
    /// h32, each without the other.
    static BunchWriter properties(const std::optional<FIntrepidNetworkGUID>& appearance,
                                  const NpcInteractInfo& info);
};

}  // namespace aoc::protocol::emit
