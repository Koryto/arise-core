#pragma once
// ============================================================================
//  protocol/emit/saddle_bag_codec.h
//
//  A crate mule's saddle bags on the wire (docs/trading.md 4.5, 4.6): the two
//  saddle-bag InteractableComponents a player loads a crate into and takes it
//  out of, and the mule's `MuleStorageState`, how many of its bags are full.
//  Every stream here is held against retail's own bits in
//  test_saddle_bag_codec.
//
//  The saddle-bag interactable, as the mule's open binds it
//  (design generator{1,2}_
//  pkt1253_3445b.bits, trading.zip tank_crates_mule_joeva_certificate
//  pkt1253, the two identical but for nothing):
//
//    [0]             no checksum
//    [SIP 14][u16 4] InteractionInputData, the fixed four-entry array:
//      [SIP 1]  [0].DisplayIcon.AssetPath.PackageName  FName
//               "/Game/UI/Icons/Items/Containers/Crates/TUI_Icon_Crate_1x1_General_T1"
//      [SIP 2]  [0].DisplayIcon.AssetPath.AssetName    FName "TUI_Icon_Crate_1x1_General_T1"
//      [SIP 6]  [0].PlayerInteractDefinition.Guid      PID_SaddleBag 0x5429e8e4fd450002, "Place Crate"
//      [SIP 66] [2].PlayerInteractDefinition.Guid      Mount_Interaction 0x62e29ce95678
//      [SIP 0]
//    [SIP 15][u16 4] CurrentInputStates: inputs 0 and 2 Individual (2) to
//                    the owner in Current and Cached, 1 and 3 Public (1),
//                    the shape of the mount's own rider zone
//                    (MountLinkCodec::rider_interaction); [SIP 0]
//    [SIP 0]         end of the rep layout
//    fields 9, 10    InteractVisibleStateMap, InteractGameplayStateMap:
//                    ArrayKey 4 against base 0, items {1: key 0}, {2: key 2},
//                    each {owner: true} (NpcInteractableCodec::append_state_maps)
//
//  No ComponentDefId (h5) at all: the saddle bags are components of the
//  mule's own Blueprint, stably named, and their ICDs --
//  ICD_Mount_Grounded_Mule_0_Saddle_Bag_1 0x5429e8e504fd0000 and _2
//  0x5429e8e502de0052 -- are the class's defaults. Retail's open sends none,
//  and neither does this. h14's element leaves are FInteractionPoint's own,
//  30 to an element (CL439850, design generator members
//  InteractionPoint: DisplayIcon is a SoftObjectPath of three leaves, 1..3;
//  PlayerInteractDefinition 6..8), the numbering MountLinkCodec writes the
//  rider's zone at for every mount, live.
//
//  What changes when the player uses a bag, retail's own:
//
//  * `InputEffectStatuses` (h3), FInputEffectStatusFlags {u32
//    InputEffectStatus, bWasInteractedWith, InteractingPlayer}, three leaves
//    to an element. Every F on a bag bumps its input's status word: the top
//    five bits count (0x08000004 the first, 0x10000004 the second ...
//    0x28000004 the fifth: SADDLE1 pkt49, metalworking pkt1986, fish
//    pkt310/531), the low bits are 4, the interaction done -- also for a
//    refusal ("Storage is Full", metalworking pkt1986; "Storage is Empty",
//    fish pkt531). The first one on an input also sets bWasInteractedWith
//    and InteractingPlayer, the player's pawn (226 bits); after that the
//    word goes alone (81 bits).
//  * `MuleStorageState` (UMountComponent, handle 12 in CL439850's
//    registration records: design generator props
//    MuleStorageState), EMuleStorageState Empty 0 / Half 1 / Full 2, two
//    bits: how many of the bags hold a crate, whichever they are -- Half
//    for bag 1 alone (SADDLE1 pkt49) and for bag 2 alone (tank_crates pkt1483),
//    Full for both (metalworking pkt2084). A change is its own 19-bit
//    stream; a mule opened loaded carries it in its mount component's whole
//    block after DissolveTimer (metalworking pkt3861, h12 = 2).
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interactable_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace aoc::protocol::emit {

class SaddleBagCodec {
public:
    // The two saddle-bag interaction records (CacheDB table 155), the class
    // defaults the stream above leaves unsaid; for the log.
    static constexpr uint64_t kSaddleBag1Interaction = 0x5429e8e504fd0000ULL;
    static constexpr uint64_t kSaddleBag2Interaction = 0x5429e8e502de0052ULL;
    // Input 0, "Place Crate" (PID_SaddleBag): load and unload. Input 2,
    // Mount_Interaction: ride, the ZoneID a 78 carries to get on.
    static constexpr uint64_t kPlaceCrate = 0x5429e8e4fd450002ULL;
    static constexpr uint64_t kMountInteraction = 0x62e29ce95678ULL;
    static constexpr uint16_t kPlaceCrateInput = 0, kRideInput = 2;
    static constexpr const char* kIconPackage = "/Game/UI/Icons/Items/Containers/Crates/TUI_Icon_Crate_1x1_General_T1";
    static constexpr const char* kIconAsset = "TUI_Icon_Crate_1x1_General_T1";

    // UInteractableComponent's handles (NpcInteractableCodec, MountLinkCodec).
    static constexpr uint64_t kInputEffectStatuses = 3, kInteractionInputData = 14, kCurrentInputStates = 15;
    static constexpr uint64_t kInputStride = 30, kIconPackageLeaf = 1, kIconAssetLeaf = 2, kInputGuidLeaf = 6;
    static constexpr uint64_t kStateStride = 4, kStateCurrent = 1, kStateCurrentGuids = 2, kStateCached = 3,
                              kStateCachedGuids = 4;
    static constexpr uint64_t kEffectStride = 3, kEffectStatus = 1, kEffectInteracted = 2, kEffectPlayer = 3;
    static constexpr uint32_t kPublic = 1, kIndividual = 2;
    static constexpr uint16_t kInputCount = 4;
    // The fast maps' ArrayReplicationKey in retail's open: the whole map
    // against base 0, the way the wallet's first send is.
    static constexpr uint32_t kOpenArrayKey = 4;

    /// The saddle bag's open: everything above for `owner`, the character
    /// whose mule it is -- the one player its inputs are open to.
    static BunchWriter interaction(const std::array<uint32_t, 4>& owner, uint32_t array_key = kOpenArrayKey) {
        BunchWriter out;
        out.write_bit(0);  // no checksum
        out.write_sip(kInteractionInputData);
        out.write_uint16(kInputCount);
        out.write_sip(kPlaceCrateInput * kInputStride + kIconPackageLeaf);
        out.write_fname_string(kIconPackage);
        out.write_sip(kPlaceCrateInput * kInputStride + kIconAssetLeaf);
        out.write_fname_string(kIconAsset);
        out.write_sip(kPlaceCrateInput * kInputStride + kInputGuidLeaf);
        out.write_uint64(kPlaceCrate);
        out.write_sip(kRideInput * kInputStride + kInputGuidLeaf);
        out.write_uint64(kMountInteraction);
        out.write_sip(0);  // end of InteractionInputData's elements
        out.write_sip(kCurrentInputStates);
        out.write_uint16(kInputCount);
        for (uint64_t input = 0; input < kInputCount; ++input) {
            const uint64_t element = input * kStateStride;
            const bool owners = input == kPlaceCrateInput || input == kRideInput;
            out.write_sip(element + kStateCurrent);
            out.write_bits(owners ? kIndividual : kPublic, 4);
            if (!owners) continue;
            out.write_sip(element + kStateCurrentGuids);
            write_one_guid(out, owner);
            out.write_sip(element + kStateCached);
            out.write_bits(kIndividual, 4);
            out.write_sip(element + kStateCachedGuids);
            write_one_guid(out, owner);
        }
        out.write_sip(0);  // end of CurrentInputStates' elements
        out.write_sip(0);  // end of the rep layout
        NpcInteractableCodec::append_state_maps(out, {kPlaceCrateInput, kRideInput}, owner, array_key);
        return out;
    }

    /// InputEffectStatus for the `count`-th use of an input (1 the first):
    /// the count in the top five bits, 4 below, as every retail answer at a
    /// saddle bag has it. Wraps after 31, as five bits do.
    static constexpr uint32_t kEffectDone = 4;
    static constexpr uint32_t effect_status(uint32_t count) { return (count & 31u) << 27 | kEffectDone; }

    /// One input's InputEffectStatuses element changed: the status word,
    /// and -- `player` given -- bWasInteractedWith and the pawn that used it,
    /// which retail sends the first time an input is used only.
    static BunchWriter input_effect(uint16_t input, uint32_t status,
                                    const std::optional<FIntrepidNetworkGUID>& player = std::nullopt) {
        if (input >= kInputCount) throw std::invalid_argument("an interactable has four inputs");
        BunchWriter out;
        out.write_bit(0);  // no checksum
        out.write_sip(kInputEffectStatuses);
        out.write_uint16(kInputCount);
        const uint64_t element = input * kEffectStride;
        out.write_sip(element + kEffectStatus);
        out.write_uint32(status);
        if (player) {
            out.write_sip(element + kEffectInteracted);
            out.write_bit(1);
            out.write_sip(element + kEffectPlayer);
            write_intrepid_guid(out, *player);
        }
        out.write_sip(0);  // end of InputEffectStatuses' elements
        out.write_sip(0);  // end of the rep layout
        return out;
    }
    static BunchWriter input_effect_block(const FIntrepidNetworkGUID& interactable, uint16_t input, uint32_t status,
                                          const std::optional<FIntrepidNetworkGUID>& player = std::nullopt) {
        return write_subobject_rep_layout_block(interactable, input_effect(input, status, player));
    }

    /// UMountComponent::MuleStorageState: how many bags hold a crate.
    static constexpr uint64_t kMuleStorageState = 12;
    static constexpr uint8_t kEmpty = 0, kHalf = 1, kFull = 2;
    static constexpr uint8_t storage_state(size_t loaded_bags) {
        return loaded_bags == 0 ? kEmpty : loaded_bags == 1 ? kHalf : kFull;
    }
    /// The state as a change of its own: [0][SIP 12][2 bits][SIP 0], 19 bits.
    static BunchWriter storage(uint8_t state) {
        if (state > kFull) throw std::invalid_argument("EMuleStorageState is Empty, Half or Full");
        BunchWriter out;
        out.write_bit(0);  // no checksum
        out.write_sip(kMuleStorageState);
        out.write_bits(state, 2);
        out.write_sip(0);
        return out;
    }
    static BunchWriter storage_block(const FIntrepidNetworkGUID& mount_component, uint8_t state) {
        return write_subobject_rep_layout_block(mount_component, storage(state));
    }

    /// A part the open only names, with nothing of its own to replicate: the
    /// bag's mesh, as retail binds SaddleBag1 and SaddleBag2 (0 bits, no rep
    /// layout: pkt1253's own blocks).
    static BunchWriter bound(const FIntrepidNetworkGUID& component) {
        BunchWriter out;
        out.write_bit(0);  // no rep layout stream
        out.write_bit(0);  // addressed to a sub-object
        write_intrepid_guid(out, component);
        out.write_bit(1);  // stably named
        out.write_sip(0);  // nothing follows
        return out;
    }

private:
    // A StateGuids array of one FGuid: [u16 1] then its four words as
    // leaves 1..4 of element 0 and a terminator, as MountLinkCodec writes the
    // rider zone's.
    static void write_one_guid(BunchWriter& out, const std::array<uint32_t, 4>& guid) {
        out.write_uint16(1);
        for (uint32_t word = 0; word < 4; ++word) {
            out.write_sip(1 + word);
            out.write_uint32(guid[word]);
        }
        out.write_sip(0);
    }
};

}  // namespace aoc::protocol::emit
