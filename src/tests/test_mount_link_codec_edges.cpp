// The six numbers the existing suite cannot see change: MountPtr's handle, the
// controller's two pawn handles, both ArrayNum widths, the socket handle inside
// the rider's own element, the one zone that carries StateGuids and Cached, and
// the handle Cached itself sits at -- each pinned at the exact value the code
// writes, not merely at "it did not crash".
//
// The suite this sits beside builds with -DNDEBUG, under which <cassert>
// compiles to nothing, so CHECK is what aborts -- here as in
// test_mount_link_codec.cpp.
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#undef NDEBUG

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::GuidBoolMapCodec;
using aoc::protocol::emit::MountLinkCodec;

// Reads a block back the way the client's actor channel does; the same shape
// test_mount_link_codec's own Reader has, plus the nested-array element
// reader (four guid words at handles 1..4 inside the element, then SIP 0).
struct Reader {
    const BunchWriter& block;
    size_t pos = 0;
    size_t bytes() const { return (block.bit_pos() + 7) / 8; }
    uint64_t bits(int n) { return ue5::read_bits(block.data(), bytes(), pos, n); }
    uint64_t sip() { return ue5::read_sip(block.data(), bytes(), pos); }
    uint64_t handle() { return sip(); }
    std::string fname() {
        CHECK(bits(1) == 0, "an FName outside the EName table starts with a clear bit");
        const auto length = static_cast<uint32_t>(bits(32));
        std::string name;
        for (uint32_t i = 0; i + 1 < length; ++i) name += static_cast<char>(bits(8));
        CHECK(bits(8) == 0, "the FString is NUL terminated");
        CHECK(bits(32) == 0, "the FName number is zero");
        return name;
    }
    void reference(uint64_t object_id, uint32_t server_id, uint32_t randomizer) {
        CHECK(bits(64) == object_id, "object id");
        CHECK(bits(32) == server_id, "server id");
        CHECK(bits(32) == randomizer, "randomizer");
    }
    // guid_command_words: four u32 commands at handles 1..4 within the nested
    // array element, then the element's own SIP 0 terminator.
    void guid_command_words(const std::array<uint32_t, 4>& words) {
        for (uint32_t word = 0; word < 4; ++word) {
            CHECK(sip() == 1 + word, "one handle per word, ascending from 1");
            CHECK(bits(32) == words[word], "the word");
        }
        CHECK(sip() == 0, "the nested GUID list is terminated");
    }
    void ends() {
        CHECK(sip() == 0, "the handle list is terminated");
        CHECK(pos == block.bit_pos(), "nothing after the terminator");
    }
};

int bit_of(const BunchWriter& w, size_t index) {
    return (w.data()[index / 8] >> (index % 8)) & 1;
}

// An actor-level block: the two header bits, the length, then the property
// stream, which has to end exactly where the block does.
Reader actor_block(const BunchWriter& block) {
    Reader in{block};
    CHECK(in.bits(1) == 1, "a rep layout stream");
    CHECK(in.bits(1) == 1, "addressed to the channel's actor itself");
    const auto length = in.sip();
    CHECK(in.pos + length == block.bit_pos(), "the length prefix covers exactly the properties");
    CHECK(in.bits(1) == 0, "no checksum");
    return in;
}

// InteractInfo's MountPtr: the block is a subobject block on the component
// (write_subobject_rep_layout_block), so [1][0][128-bit component GUID]
// [1 stably named][SIP payload bits][payload].
void the_mount_link_is_written_under_handle_three() {
    const auto block = MountLinkCodec::mounted(0x62e29ce95678ULL, 0xAABBCCDDEEFFULL, 60, 0x0BADC0DE);
    CHECK(block.bit_pos() == 292, "2 header bits + 128-bit GUID + 1 + a two-byte length + 145 payload bits");
    Reader in{block};
    CHECK(in.bits(1) == 1, "a rep layout stream");
    CHECK(in.bits(1) == 0, "addressed to the InteractInfo subobject");
    in.reference(0x62e29ce95678ULL, 0, 0);
    CHECK(in.bits(1) == 1, "stably named");
    const auto length = in.sip();
    CHECK(in.pos + length == block.bit_pos(), "the length prefix covers exactly the properties");
    CHECK(in.bits(1) == 0, "no checksum");
    // kMountPtr is the character's own mount, handle 3 of UCharacterSecondaryInfo
    // (`design generator handles MountPtr`, mount_link_codec.h:13).
    CHECK(in.handle() == 3, "the mount is written under handle 3");
    CHECK(MountLinkCodec::kMountPtr == 3, "kMountPtr is 3");
    in.reference(0xAABBCCDDEEFFULL, 60, 0x0BADC0DEu);
    in.ends();
}

// Both of the controller's own pawns, in the order the header numbers them:
// 49 ControllersOriginalPawn then 50 ControlledExternalPawn, one handle and
// one 128-bit reference each, then the terminator.
void the_controller_carries_both_pawns() {
    const MountLinkCodec::Reference original{0x1111222233334444ULL, 60u, 0x0A0B0C0Du};
    const MountLinkCodec::Reference external{0x9999888877776666ULL, 61u, 0x1A1B1C1Du};
    const auto block = MountLinkCodec::controls_external(original, external);
    CHECK(block.bit_pos() == 299, "2 header bits + a two-byte length + 281 payload bits");
    auto in = actor_block(block);
    CHECK(in.handle() == 49, "ControllersOriginalPawn is handle 49");
    CHECK(MountLinkCodec::kControllersOriginalPawn == 49, "kControllersOriginalPawn is 49");
    in.reference(original.object_id, original.server_id, original.randomizer);
    CHECK(in.handle() == 50, "ControlledExternalPawn is handle 50, the one right after it");
    CHECK(MountLinkCodec::kControlledExternalPawn == 50, "kControlledExternalPawn is 50");
    in.reference(external.object_id, external.server_id, external.randomizer);
    in.ends();
}

const std::array<uint32_t, 4> kOwnerWords{0xA0A0A0A0u, 0xB1B1B1B1u, 0xC2C2C2C2u, 0xD3D3D3D3u};

// rider_interaction's element for the rider's own zone, base 60: the array's
// ArrayNum is a u16 (16 bits, the width docs/embersprings.md reads off the
// CL439850 capture, bit 250), and every handle inside the element is
// base + the field position, so the socket sits at 60 + 14 = 74.
void the_riders_own_zone_binds_only_its_own() {
    const std::optional<std::array<uint32_t, 4>> owner{kOwnerWords};
    const MountLinkCodec::RiderInteractionPoint point{0x62e29ce95678ULL, "Mount_Interaction", "MountSocket",
                                                      0xA441A92D1A4835C9ULL, true, false};
    const auto stream = MountLinkCodec::rider_interaction(point, owner);

    Reader in{stream};
    CHECK(in.bits(1) == 0, "no checksum");
    CHECK(in.handle() == MountLinkCodec::kInteractionInputData, "InteractionInputData");
    CHECK(in.bits(16) == 4, "ArrayNum 4 in a u16, the fixed width the code writes it at");

    const uint64_t base = MountLinkCodec::kRiderZone * MountLinkCodec::kInteractionEntryStride;
    CHECK(base == 60, "zone 2 of a 30-handle element");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionGuid, "the point's own Guid");
    CHECK(in.bits(64) == point.guid, "the guid");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionName, "the point's Name");
    CHECK(in.fname() == "Mount_Interaction", "the name");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionCanAttach, "bCanCharacterAttach");
    CHECK(in.bits(1) == 1, "set");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionSocket, "AttachmentSocketName");
    CHECK(base + MountLinkCodec::kInteractionSocket == 74, "60 + 14");
    CHECK(in.fname() == "MountSocket", "the socket");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionHeldHidden, "bShouldHeldItemsBeHidden");
    CHECK(in.bits(1) == 1, "set, this point asks for it");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionAnimation, "AttachmentAnimation");
    CHECK(in.bits(32) == static_cast<uint32_t>(point.animation_class_object_id), "the class id, low");
    CHECK(in.bits(32) == static_cast<uint32_t>(point.animation_class_object_id >> 32), "the class id, high");
    CHECK(in.bits(32) == 0, "server id 0");
    CHECK(in.bits(32) == 0, "randomizer 0");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionRealignCamera, "bDoesAttachmentRealignCamera");
    CHECK(in.bits(1) == 0, "clear, this point asks for it");
    CHECK(in.handle() == 0, "end of the array's own element list");

    // CurrentInputStates: ArrayNum 4 at the same fixed width, then the four
    // zones. Only the rider's own zone carries more than its Current state --
    // the other three stop there and go straight on to the next element.
    CHECK(in.handle() == MountLinkCodec::kCurrentInputStates, "CurrentInputStates");
    CHECK(in.bits(16) == 4, "ArrayNum 4 in a u16 again");
    for (uint64_t zone = 0; zone < 4; ++zone) {
        const uint64_t elem = zone * MountLinkCodec::kInteractionStateStride;
        CHECK(in.handle() == elem + MountLinkCodec::kInteractionStateCurrent, "the zone's own Current state");
        const bool rider = zone == MountLinkCodec::kRiderZone;
        CHECK(in.bits(4) == (rider ? MountLinkCodec::kIndividualInteraction : MountLinkCodec::kPublicInteraction),
              "Individual to the owner for the rider's zone, Public for the rest");
        if (!rider) continue;
        CHECK(in.handle() == elem + MountLinkCodec::kInteractionStateCurrentGuids, "Current.StateGuids");
        CHECK(in.bits(16) == 1, "the owner alone");
        in.guid_command_words(kOwnerWords);
        CHECK(in.handle() == elem + MountLinkCodec::kInteractionStateCached, "Cached.InteractionState");
        CHECK(elem + MountLinkCodec::kInteractionStateCached == 11, "zone 2 at 8, + 3");
        CHECK(in.bits(4) == MountLinkCodec::kIndividualInteraction, "also Individual");
        CHECK(in.handle() == elem + MountLinkCodec::kInteractionStateCachedGuids, "Cached.StateGuids");
        CHECK(in.bits(16) == 1, "the owner alone again");
        in.guid_command_words(kOwnerWords);
    }
    CHECK(in.handle() == 0, "end of CurrentInputStates' own element list");
    CHECK(in.handle() == 0, "end of the changed handles");

    // The two fast maps follow the property list, keyed by the rider's own
    // zone: InteractVisibleStateMap (field 9) then InteractGameplayStateMap
    // (field 10), the same key and the same guid, ArrayKey kLiveArrayKey.
    const std::vector<std::array<uint32_t, 4>> guids{kOwnerWords};
    const auto visible = GuidBoolMapCodec::write_guid_bool_map(
        GuidBoolMapCodec::kInteractVisibleStateMap, GuidBoolMapCodec::kLiveArrayKey,
        static_cast<int64_t>(MountLinkCodec::kRiderZone), guids);
    const auto gameplay = GuidBoolMapCodec::write_guid_bool_map(
        GuidBoolMapCodec::kInteractGameplayStateMap, GuidBoolMapCodec::kLiveArrayKey,
        static_cast<int64_t>(MountLinkCodec::kRiderZone), guids);
    for (size_t i = 0; i < visible.bit_pos(); ++i)
        CHECK(in.bits(1) == bit_of(visible, i), "the visible-state map, bit for bit");
    for (size_t i = 0; i < gameplay.bit_pos(); ++i)
        CHECK(in.bits(1) == bit_of(gameplay, i), "the gameplay-state map, bit for bit");
    CHECK(in.pos == stream.bit_pos(), "and they are the whole tail of the block");
}

// With no owner GUID there is nothing to name Individual to, so the block stops
// on the changed-handle terminator: the same ArrayNum, the same element, and
// not a single CurrentInputStates command after it.
void without_an_owner_the_block_ends_on_the_terminator() {
    const MountLinkCodec::RiderInteractionPoint point{0x62e29ce95678ULL, "Mount_Interaction", "MountSocket",
                                                      0xA441A92D1A4835C9ULL, true, false};
    const auto stream = MountLinkCodec::rider_interaction(point);
    Reader in{stream};
    CHECK(in.bits(1) == 0, "no checksum");
    CHECK(in.handle() == MountLinkCodec::kInteractionInputData, "InteractionInputData");
    CHECK(in.bits(16) == 4, "ArrayNum 4 in a u16, the fixed width the code writes it at");
    const uint64_t base = MountLinkCodec::kRiderZone * MountLinkCodec::kInteractionEntryStride;
    CHECK(in.handle() == base + MountLinkCodec::kInteractionGuid, "the point's own Guid");
    CHECK(in.bits(64) == point.guid, "the guid");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionName, "the point's Name");
    CHECK(in.fname() == "Mount_Interaction", "the name");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionCanAttach, "bCanCharacterAttach");
    CHECK(in.bits(1) == 1, "set");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionSocket, "AttachmentSocketName");
    CHECK(in.fname() == "MountSocket", "the socket");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionHeldHidden, "bShouldHeldItemsBeHidden");
    CHECK(in.bits(1) == 1, "set, this point asks for it");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionAnimation, "AttachmentAnimation");
    CHECK(in.bits(32) == static_cast<uint32_t>(0xA441A92D1A4835C9ULL), "the animation class id, low");
    CHECK(in.bits(32) == static_cast<uint32_t>(0xA441A92D1A4835C9ULL >> 32), "the animation class id, high");
    CHECK(in.bits(32) == 0, "server id 0");
    CHECK(in.bits(32) == 0, "randomizer 0");
    CHECK(in.handle() == base + MountLinkCodec::kInteractionRealignCamera, "bDoesAttachmentRealignCamera");
    CHECK(in.bits(1) == 0, "clear, this point asks for it");
    CHECK(in.handle() == 0, "end of the array's own element list");
    CHECK(in.handle() == 0, "end of the changed handles, the last command in the block");
    CHECK(in.pos == stream.bit_pos(), "nothing at all after it, not a fast map either");
}

}  // namespace

int main() {
    the_mount_link_is_written_under_handle_three();
    the_controller_carries_both_pawns();
    the_riders_own_zone_binds_only_its_own();
    without_an_owner_the_block_ends_on_the_terminator();
    std::cout << "test_mount_link_codec_edges: ok\n";
    return 0;
}
