// The layout these edge cases run against is cited in src/tests/test_saddle_bag_codec.cpp
// (docs/trading.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// The edge cases, refusals, SIP field readers, and storage states for saddle bags.
#include "protocol/emit/saddle_bag_codec.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::GuidBoolMapCodec;
using aoc::protocol::emit::SaddleBagCodec;

bool same_guid(const FIntrepidNetworkGUID& a, const FIntrepidNetworkGUID& b) {
    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
}

std::string read_fname_string(const uint8_t* data, size_t len, size_t& at) {
    const auto hardcoded = ue5::read_bits(data, len, at, 1);
    assert(hardcoded == 0);
    const auto str_len = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
    assert(str_len > 0);
    std::string s;
    s.reserve(static_cast<size_t>(str_len - 1));
    for (int32_t i = 0; i < str_len - 1; ++i) {
        s.push_back(static_cast<char>(ue5::read_bits(data, len, at, 8)));
    }
    const auto nul = ue5::read_bits(data, len, at, 8);
    assert(nul == 0);
    const auto number = ue5::read_bits(data, len, at, 32);
    assert(number == 0);
    return s;
}

void check_one_guid(const uint8_t* data, size_t len, size_t& at, const std::array<uint32_t, 4>& expected) {
    const auto count = ue5::read_bits(data, len, at, 16);
    assert(count == 1);
    for (uint32_t word = 0; word < 4; ++word) {
        const auto leaf = ue5::read_sip(data, len, at);
        assert(leaf == 1 + word);
        const auto val = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        assert(val == expected[word]);
    }
    const auto term = ue5::read_sip(data, len, at);
    assert(term == 0);
}

void verify_storage_stream(uint8_t state) {
    const auto writer = SaddleBagCodec::storage(state);
    assert(writer.bit_pos() == 19);
    const auto* data = writer.data();
    const size_t len = writer.bytes().size();
    size_t at = 0;

    assert(ue5::read_bits(data, len, at, 1) == 0);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kMuleStorageState);
    assert(ue5::read_bits(data, len, at, 2) == state);
    assert(ue5::read_sip(data, len, at) == 0);
    assert(at == writer.bit_pos());
}

void verify_storage_block_stream(const FIntrepidNetworkGUID& comp, uint8_t state) {
    const auto block = SaddleBagCodec::storage_block(comp, state);
    assert(block.bit_pos() == 158);
    const auto* data = block.data();
    const size_t len = block.bytes().size();
    size_t at = 0;

    assert(ue5::read_bits(data, len, at, 1) == 1);
    assert(ue5::read_bits(data, len, at, 1) == 0);
    const auto read_comp = aoc::protocol::emit::read_intrepid_guid(data, len, at);
    assert((same_guid(read_comp, comp)));
    assert(ue5::read_bits(data, len, at, 1) == 1);
    const auto payload_len = ue5::read_sip(data, len, at);
    assert(payload_len == 19);
    const size_t payload_start = at;

    assert(ue5::read_bits(data, len, at, 1) == 0);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kMuleStorageState);
    assert(ue5::read_bits(data, len, at, 2) == state);
    assert(ue5::read_sip(data, len, at) == 0);

    assert(at - payload_start == payload_len);
    assert(at == block.bit_pos());
}

void verify_input_effect_stream(uint16_t input, uint32_t status, const std::optional<FIntrepidNetworkGUID>& player) {
    const auto writer = SaddleBagCodec::input_effect(input, status, player);
    const size_t expected_bits = player.has_value() ? 226 : 81;
    assert(writer.bit_pos() == expected_bits);
    const auto* data = writer.data();
    const size_t len = writer.bytes().size();
    size_t at = 0;

    assert(ue5::read_bits(data, len, at, 1) == 0);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kInputEffectStatuses);
    assert(ue5::read_bits(data, len, at, 16) == SaddleBagCodec::kInputCount);

    const uint64_t element = input * SaddleBagCodec::kEffectStride;
    assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectStatus);
    assert(ue5::read_bits(data, len, at, 32) == status);

    if (player.has_value()) {
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectInteracted);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectPlayer);
        const auto read_player = aoc::protocol::emit::read_intrepid_guid(data, len, at);
        assert((same_guid(read_player, *player)));
    }

    assert(ue5::read_sip(data, len, at) == 0);
    assert(ue5::read_sip(data, len, at) == 0);
    assert(at == writer.bit_pos());
}

void verify_input_effect_block_stream(const FIntrepidNetworkGUID& comp, uint16_t input, uint32_t status,
                                      const std::optional<FIntrepidNetworkGUID>& player) {
    const auto block = SaddleBagCodec::input_effect_block(comp, input, status, player);
    const size_t expected_payload_bits = player.has_value() ? 226 : 81;
    const size_t expected_total_bits = player.has_value() ? 373 : 220;
    assert(block.bit_pos() == expected_total_bits);
    const auto* data = block.data();
    const size_t len = block.bytes().size();
    size_t at = 0;

    assert(ue5::read_bits(data, len, at, 1) == 1);
    assert(ue5::read_bits(data, len, at, 1) == 0);
    const auto read_comp = aoc::protocol::emit::read_intrepid_guid(data, len, at);
    assert((same_guid(read_comp, comp)));
    assert(ue5::read_bits(data, len, at, 1) == 1);
    const auto payload_len = ue5::read_sip(data, len, at);
    assert(payload_len == expected_payload_bits);
    const size_t payload_start = at;

    assert(ue5::read_bits(data, len, at, 1) == 0);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kInputEffectStatuses);
    assert(ue5::read_bits(data, len, at, 16) == SaddleBagCodec::kInputCount);

    const uint64_t element = input * SaddleBagCodec::kEffectStride;
    assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectStatus);
    assert(ue5::read_bits(data, len, at, 32) == status);

    if (player.has_value()) {
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectInteracted);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kEffectPlayer);
        const auto read_player = aoc::protocol::emit::read_intrepid_guid(data, len, at);
        assert((same_guid(read_player, *player)));
    }

    assert(ue5::read_sip(data, len, at) == 0);
    assert(ue5::read_sip(data, len, at) == 0);

    assert(at - payload_start == payload_len);
    assert(at == block.bit_pos());
}

void verify_interaction_stream(const std::array<uint32_t, 4>& owner, uint32_t array_key) {
    const auto writer = SaddleBagCodec::interaction(owner, array_key);
    assert(writer.bit_pos() == 3445);
    const auto* data = writer.data();
    const size_t len = writer.bytes().size();
    size_t at = 0;

    assert(ue5::read_bits(data, len, at, 1) == 0);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kInteractionInputData);
    assert(ue5::read_bits(data, len, at, 16) == SaddleBagCodec::kInputCount);

    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kPlaceCrateInput * SaddleBagCodec::kInputStride + SaddleBagCodec::kIconPackageLeaf);
    assert(read_fname_string(data, len, at) == SaddleBagCodec::kIconPackage);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kPlaceCrateInput * SaddleBagCodec::kInputStride + SaddleBagCodec::kIconAssetLeaf);
    assert(read_fname_string(data, len, at) == SaddleBagCodec::kIconAsset);
    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kPlaceCrateInput * SaddleBagCodec::kInputStride + SaddleBagCodec::kInputGuidLeaf);
    assert(ue5::read_bits(data, len, at, 64) == SaddleBagCodec::kPlaceCrate);

    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kRideInput * SaddleBagCodec::kInputStride + SaddleBagCodec::kInputGuidLeaf);
    assert(ue5::read_bits(data, len, at, 64) == SaddleBagCodec::kMountInteraction);
    assert(ue5::read_sip(data, len, at) == 0);

    assert(ue5::read_sip(data, len, at) == SaddleBagCodec::kCurrentInputStates);
    assert(ue5::read_bits(data, len, at, 16) == SaddleBagCodec::kInputCount);
    for (uint64_t input = 0; input < SaddleBagCodec::kInputCount; ++input) {
        const uint64_t element = input * SaddleBagCodec::kStateStride;
        const bool is_owner = (input == SaddleBagCodec::kPlaceCrateInput || input == SaddleBagCodec::kRideInput);
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kStateCurrent);
        assert(ue5::read_bits(data, len, at, 4) == (is_owner ? SaddleBagCodec::kIndividual : SaddleBagCodec::kPublic));
        if (!is_owner) continue;

        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kStateCurrentGuids);
        check_one_guid(data, len, at, owner);
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kStateCached);
        assert(ue5::read_bits(data, len, at, 4) == SaddleBagCodec::kIndividual);
        assert(ue5::read_sip(data, len, at) == element + SaddleBagCodec::kStateCachedGuids);
        check_one_guid(data, len, at, owner);
    }
    assert(ue5::read_sip(data, len, at) == 0);
    assert(ue5::read_sip(data, len, at) == 0);

    const uint32_t expected_fields[2] = {GuidBoolMapCodec::kInteractVisibleStateMap, GuidBoolMapCodec::kInteractGameplayStateMap};
    for (uint32_t expected_field : expected_fields) {
        assert(ue5::read_serialize_int(data, len, at, GuidBoolMapCodec::kFieldMax) == expected_field);
        const auto payload_bits = ue5::read_sip(data, len, at);
        assert(payload_bits == 705);
        const size_t payload_start = at;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 32) == array_key);
        assert(ue5::read_bits(data, len, at, 32) == 0);
        assert(ue5::read_bits(data, len, at, 32) == 0);
        assert(ue5::read_bits(data, len, at, 32) == 2);

        assert(ue5::read_bits(data, len, at, 32) == 1);
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(SaddleBagCodec::kPlaceCrateInput));
        assert(ue5::read_bits(data, len, at, 32) == 1);
        for (uint32_t w = 0; w < 4; ++w) {
            assert(ue5::read_bits(data, len, at, 32) == owner[w]);
        }
        assert(ue5::read_bits(data, len, at, 32) == 1);

        assert(ue5::read_bits(data, len, at, 32) == 2);
        assert(ue5::read_bits(data, len, at, 64) == static_cast<uint64_t>(SaddleBagCodec::kRideInput));
        assert(ue5::read_bits(data, len, at, 32) == 1);
        for (uint32_t w = 0; w < 4; ++w) {
            assert(ue5::read_bits(data, len, at, 32) == owner[w]);
        }
        assert(ue5::read_bits(data, len, at, 32) == 1);

        assert(at - payload_start == payload_bits);
    }
    assert(at == writer.bit_pos());
}

}  // namespace

int main() {
    // ---- 1. Published constants ---------------------------------------------
    // Published constants pin the interaction ICDs, input handles, strides, and permissions.
    assert(SaddleBagCodec::kSaddleBag1Interaction == 0x5429e8e504fd0000ULL);
    assert(SaddleBagCodec::kSaddleBag2Interaction == 0x5429e8e502de0052ULL);
    assert(SaddleBagCodec::kPlaceCrate == 0x5429e8e4fd450002ULL);
    assert(SaddleBagCodec::kMountInteraction == 0x62e29ce95678ULL);
    assert(SaddleBagCodec::kPlaceCrateInput == 0);
    assert(SaddleBagCodec::kRideInput == 2);
    assert(SaddleBagCodec::kInputEffectStatuses == 3);
    assert(SaddleBagCodec::kInteractionInputData == 14);
    assert(SaddleBagCodec::kCurrentInputStates == 15);
    assert(SaddleBagCodec::kInputStride == 30);
    assert(SaddleBagCodec::kIconPackageLeaf == 1);
    assert(SaddleBagCodec::kIconAssetLeaf == 2);
    assert(SaddleBagCodec::kInputGuidLeaf == 6);
    assert(SaddleBagCodec::kStateStride == 4);
    assert(SaddleBagCodec::kStateCurrent == 1);
    assert(SaddleBagCodec::kStateCurrentGuids == 2);
    assert(SaddleBagCodec::kStateCached == 3);
    assert(SaddleBagCodec::kStateCachedGuids == 4);
    assert(SaddleBagCodec::kEffectStride == 3);
    assert(SaddleBagCodec::kEffectStatus == 1);
    assert(SaddleBagCodec::kEffectInteracted == 2);
    assert(SaddleBagCodec::kEffectPlayer == 3);
    assert(SaddleBagCodec::kPublic == 1);
    assert(SaddleBagCodec::kIndividual == 2);
    assert(SaddleBagCodec::kInputCount == 4);
    assert(SaddleBagCodec::kOpenArrayKey == 4);
    assert(SaddleBagCodec::kEffectDone == 4);
    assert(SaddleBagCodec::kMuleStorageState == 12);
    assert(SaddleBagCodec::kEmpty == 0);
    assert(SaddleBagCodec::kHalf == 1);
    assert(SaddleBagCodec::kFull == 2);

    // ---- 2. Storage state and storage stream edges --------------------------
    // Loaded bag count maps 0 to Empty, 1 to Half, and any count 2 or higher to Full.
    assert(SaddleBagCodec::storage_state(0) == SaddleBagCodec::kEmpty);
    assert(SaddleBagCodec::storage_state(1) == SaddleBagCodec::kHalf);
    assert(SaddleBagCodec::storage_state(2) == SaddleBagCodec::kFull);
    assert(SaddleBagCodec::storage_state(3) == SaddleBagCodec::kFull);
    assert(SaddleBagCodec::storage_state(4) == SaddleBagCodec::kFull);
    assert(SaddleBagCodec::storage_state(std::numeric_limits<size_t>::max()) == SaddleBagCodec::kFull);

    // Storage stream is 19 bits and decodes field-by-field for Empty, Half, and Full.
    verify_storage_stream(SaddleBagCodec::kEmpty);
    verify_storage_stream(SaddleBagCodec::kHalf);
    verify_storage_stream(SaddleBagCodec::kFull);

    // Storage accepts state 2 (Full) just inside the limit and throws for 3, 4, and 255 outside it.
    bool refused_state3 = false;
    try {
        (void)SaddleBagCodec::storage(3);
    } catch (const std::invalid_argument& e) {
        refused_state3 = (std::string(e.what()).find("EMuleStorageState is Empty, Half or Full") != std::string::npos);
    }
    assert(refused_state3);

    bool refused_state4 = false;
    try {
        (void)SaddleBagCodec::storage(4);
    } catch (const std::invalid_argument&) {
        refused_state4 = true;
    }
    assert(refused_state4);

    bool refused_state255 = false;
    try {
        (void)SaddleBagCodec::storage(255);
    } catch (const std::invalid_argument&) {
        refused_state255 = true;
    }
    assert(refused_state255);

    // ---- 3. Storage block stream and SIP length prefix -----------------------
    // Storage block frames a 19-bit payload in a 158-bit subobject rep layout block.
    const FIntrepidNetworkGUID mount_comp{600854, 11, 1490767946u};
    verify_storage_block_stream(mount_comp, SaddleBagCodec::kEmpty);
    verify_storage_block_stream(mount_comp, SaddleBagCodec::kHalf);
    verify_storage_block_stream(mount_comp, SaddleBagCodec::kFull);

    // Storage block throws when given an invalid state just outside the limit.
    bool refused_storage_block = false;
    try {
        (void)SaddleBagCodec::storage_block(mount_comp, 3);
    } catch (const std::invalid_argument&) {
        refused_storage_block = true;
    }
    assert(refused_storage_block);

    // ---- 4. Effect status wrapping and edge values --------------------------
    // Effect status counts wrap every 32 uses (5 bits) into bits 27..31 with kEffectDone (4) below.
    assert(SaddleBagCodec::effect_status(0) == 4u);
    assert(SaddleBagCodec::effect_status(1) == 0x08000004u);
    assert(SaddleBagCodec::effect_status(2) == 0x10000004u);
    assert(SaddleBagCodec::effect_status(3) == 0x18000004u);
    assert(SaddleBagCodec::effect_status(4) == 0x20000004u);
    assert(SaddleBagCodec::effect_status(5) == 0x28000004u);
    assert(SaddleBagCodec::effect_status(6) == 0x30000004u);
    assert(SaddleBagCodec::effect_status(15) == 0x78000004u);
    assert(SaddleBagCodec::effect_status(16) == 0x80000004u);
    assert(SaddleBagCodec::effect_status(30) == 0xf0000004u);
    assert(SaddleBagCodec::effect_status(31) == 0xf8000004u);
    assert(SaddleBagCodec::effect_status(32) == 4u);
    assert(SaddleBagCodec::effect_status(33) == 0x08000004u);
    assert(SaddleBagCodec::effect_status(63) == 0xf8000004u);
    assert(SaddleBagCodec::effect_status(64) == 4u);
    assert(SaddleBagCodec::effect_status(std::numeric_limits<uint32_t>::max()) == 0xf8000004u);

    // ---- 5. Input effect refusals, strides, and field decoding --------------
    // An interactable accepts input indices 0..3 and throws for 4, 5, and 0xFFFF.
    bool refused_input4 = false;
    try {
        (void)SaddleBagCodec::input_effect(4, 0);
    } catch (const std::invalid_argument& e) {
        refused_input4 = (std::string(e.what()).find("four inputs") != std::string::npos);
    }
    assert(refused_input4);

    bool refused_input5 = false;
    try {
        (void)SaddleBagCodec::input_effect(5, 0);
    } catch (const std::invalid_argument&) {
        refused_input5 = true;
    }
    assert(refused_input5);

    bool refused_input_max = false;
    try {
        (void)SaddleBagCodec::input_effect(0xFFFF, 0);
    } catch (const std::invalid_argument&) {
        refused_input_max = true;
    }
    assert(refused_input_max);

    // Input effect block also propagates input bounds check.
    bool refused_input_block = false;
    try {
        (void)SaddleBagCodec::input_effect_block(FIntrepidNetworkGUID{1, 0, 0}, 4, 0);
    } catch (const std::invalid_argument&) {
        refused_input_block = true;
    }
    assert(refused_input_block);

    // All four valid inputs (0, 1, 2, 3) decode with correct effect stride offsets without player (81 bits).
    const uint32_t test_status = SaddleBagCodec::effect_status(1);
    verify_input_effect_stream(0, test_status, std::nullopt);
    verify_input_effect_stream(1, test_status, std::nullopt);
    verify_input_effect_stream(2, test_status, std::nullopt);
    verify_input_effect_stream(3, test_status, std::nullopt);

    // All four valid inputs decode with player pawn GUID and bWasInteractedWith (226 bits).
    const FIntrepidNetworkGUID player_pawn{598218, 11, 1490767946u};
    verify_input_effect_stream(0, test_status, player_pawn);
    verify_input_effect_stream(1, test_status, player_pawn);
    verify_input_effect_stream(2, test_status, player_pawn);
    verify_input_effect_stream(3, test_status, player_pawn);

    // Input effect block decodes 81-bit payload into 220 bits and 226-bit payload into 373 bits.
    const FIntrepidNetworkGUID bag_interactable{600860, 11, 1490767946u};
    verify_input_effect_block_stream(bag_interactable, 0, test_status, std::nullopt);
    verify_input_effect_block_stream(bag_interactable, 0, test_status, player_pawn);

    // Two input effect blocks for the two saddle bags differ only in the GUID header bits.
    const auto bag1_interactable = FIntrepidNetworkGUID::from_u64(SaddleBagCodec::kSaddleBag1Interaction);
    const auto bag2_interactable = FIntrepidNetworkGUID::from_u64(SaddleBagCodec::kSaddleBag2Interaction);
    const auto block_a = SaddleBagCodec::input_effect_block(bag1_interactable, 0, test_status, std::nullopt);
    const auto block_b = SaddleBagCodec::input_effect_block(bag2_interactable, 0, test_status, std::nullopt);
    assert(block_a.bit_pos() == 220 && block_b.bit_pos() == 220);
    assert(ue5::read_bits_at(block_a.data(), block_a.bytes().size(), 0, 2) == ue5::read_bits_at(block_b.data(), block_b.bytes().size(), 0, 2));
    assert(ue5::read_bits_at(block_a.data(), block_a.bytes().size(), 2, 64) != ue5::read_bits_at(block_b.data(), block_b.bytes().size(), 2, 64));
    assert(ue5::read_bits_at(block_a.data(), block_a.bytes().size(), 2, 64) == SaddleBagCodec::kSaddleBag1Interaction);
    assert(ue5::read_bits_at(block_b.data(), block_b.bytes().size(), 2, 64) == SaddleBagCodec::kSaddleBag2Interaction);
    size_t at_guid_a = 2, at_guid_b = 2;
    const auto read_guid_a = aoc::protocol::emit::read_intrepid_guid(block_a.data(), block_a.bytes().size(), at_guid_a);
    const auto read_guid_b = aoc::protocol::emit::read_intrepid_guid(block_b.data(), block_b.bytes().size(), at_guid_b);
    assert((same_guid(read_guid_a, bag1_interactable)));
    assert((same_guid(read_guid_b, bag2_interactable)));
    assert(!same_guid(read_guid_a, read_guid_b));
    assert(ue5::read_bits_at(block_a.data(), block_a.bytes().size(), 130, 64) == ue5::read_bits_at(block_b.data(), block_b.bytes().size(), 130, 64));
    assert(ue5::read_bits_at(block_a.data(), block_a.bytes().size(), 194, 26) == ue5::read_bits_at(block_b.data(), block_b.bytes().size(), 194, 26));

    // ---- 6. Mesh binding and comparing the two saddle bags -------------------
    // Mesh bound block is 139 bits and decodes flags and component GUID.
    const FIntrepidNetworkGUID bag1_mesh{600858, 11, 1490767946u};
    const FIntrepidNetworkGUID bag2_mesh{600860, 11, 1490767946u};
    const auto bound1 = SaddleBagCodec::bound(bag1_mesh);
    const auto bound2 = SaddleBagCodec::bound(bag2_mesh);
    assert(bound1.bit_pos() == 139 && bound2.bit_pos() == 139);

    const auto* bdata1 = bound1.data();
    const size_t blen1 = bound1.bytes().size();
    size_t bat1 = 0;
    assert(ue5::read_bits(bdata1, blen1, bat1, 1) == 0);
    assert(ue5::read_bits(bdata1, blen1, bat1, 1) == 0);
    const auto bread1 = aoc::protocol::emit::read_intrepid_guid(bdata1, blen1, bat1);
    assert((same_guid(bread1, bag1_mesh)));
    assert(ue5::read_bits(bdata1, blen1, bat1, 1) == 1);
    assert(ue5::read_sip(bdata1, blen1, bat1) == 0);
    assert(bat1 == bound1.bit_pos());

    // Saddle bag 1 and 2 mesh blocks differ only in the 128-bit NetGUID payload.
    const auto* bdata2 = bound2.data();
    const size_t blen2 = bound2.bytes().size();
    assert(ue5::read_bits_at(bdata1, blen1, 0, 2) == ue5::read_bits_at(bdata2, blen2, 0, 2));
    assert(ue5::read_bits_at(bdata1, blen1, 2, 64) != ue5::read_bits_at(bdata2, blen2, 2, 64));
    assert(ue5::read_bits_at(bdata1, blen1, 130, 9) == ue5::read_bits_at(bdata2, blen2, 130, 9));

    // ---- 7. Interaction stream decoding, custom array keys, and owners -----
    // Interaction stream decodes field-by-field for default open array key (4).
    const std::array<uint32_t, 4> owner1{{0x21d7e44au, 0x46e04521u, 0xb95c342du, 0x5829995bu}};
    verify_interaction_stream(owner1, SaddleBagCodec::kOpenArrayKey);

    // Interaction stream decodes with custom array key propagated to both state maps.
    const uint32_t custom_array_key = 42;
    verify_interaction_stream(owner1, custom_array_key);

    // Different owner GUIDs produce distinct streams of identical 3445-bit length.
    const std::array<uint32_t, 4> owner2{{0x11223344u, 0x55667788u, 0x99aabbccu, 0xddeeff00u}};
    const auto inter1 = SaddleBagCodec::interaction(owner1, 4);
    const auto inter2 = SaddleBagCodec::interaction(owner2, 4);
    assert(inter1.bit_pos() == 3445 && inter2.bit_pos() == 3445);
    assert(std::memcmp(inter1.data(), inter2.data(), inter1.bytes().size()) != 0);

    // Two interaction calls with identical arguments yield identical streams (deterministic).
    const auto inter1_dup = SaddleBagCodec::interaction(owner1, 4);
    assert(inter1.bytes() == inter1_dup.bytes());

    // ---- 8. Multi-step state sequence: load, unload, and empty refusal -------
    // Driving a mule through bag operations tracks storage state and input effects at each step.
    size_t loaded_crates = 0;
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kEmpty);
    const auto st0 = SaddleBagCodec::storage(SaddleBagCodec::storage_state(loaded_crates));
    assert(st0.bit_pos() == 19);

    // Step 1: Place crate in bag 1 (first use on bag 1: count 1, sets interacted and player).
    const auto use1 = SaddleBagCodec::input_effect(SaddleBagCodec::kPlaceCrateInput, SaddleBagCodec::effect_status(1), player_pawn);
    assert(use1.bit_pos() == 226);
    loaded_crates += 1;
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kHalf);
    const auto st1 = SaddleBagCodec::storage(SaddleBagCodec::storage_state(loaded_crates));
    assert(st1.bit_pos() == 19);

    // Step 2: Place crate in bag 2 (first use on bag 2: count 1, sets interacted and player).
    const auto use2 = SaddleBagCodec::input_effect(SaddleBagCodec::kPlaceCrateInput, SaddleBagCodec::effect_status(1), player_pawn);
    assert(use2.bit_pos() == 226);
    loaded_crates += 1;
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kFull);
    const auto st2 = SaddleBagCodec::storage(SaddleBagCodec::storage_state(loaded_crates));
    assert(st2.bit_pos() == 19);

    // Step 3: Unload crate from bag 1 (second use: count 2, status word alone).
    const auto use3 = SaddleBagCodec::input_effect(SaddleBagCodec::kPlaceCrateInput, SaddleBagCodec::effect_status(2), std::nullopt);
    assert(use3.bit_pos() == 81);
    loaded_crates -= 1;
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kHalf);
    const auto st3 = SaddleBagCodec::storage(SaddleBagCodec::storage_state(loaded_crates));
    assert(st3.bit_pos() == 19);

    // Step 4: Unload crate from bag 2 (second use: count 2, status word alone).
    const auto use4 = SaddleBagCodec::input_effect(SaddleBagCodec::kPlaceCrateInput, SaddleBagCodec::effect_status(2), std::nullopt);
    assert(use4.bit_pos() == 81);
    loaded_crates -= 1;
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kEmpty);
    const auto st4 = SaddleBagCodec::storage(SaddleBagCodec::storage_state(loaded_crates));
    assert(st4.bit_pos() == 19);

    // Step 5: Refused unload when empty (third use: count 3, status word alone, storage unchanged).
    const auto use5 = SaddleBagCodec::input_effect(SaddleBagCodec::kPlaceCrateInput, SaddleBagCodec::effect_status(3), std::nullopt);
    assert(use5.bit_pos() == 81);
    assert(SaddleBagCodec::storage_state(loaded_crates) == SaddleBagCodec::kEmpty);

    std::cout << "test_saddle_bag_codec_edges: ok\n";
    return 0;
}
