// The layout these edge cases run against is cited in src/tests/test_construction_codec.cpp
// (protocol notes). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge cases, limits, refusal paths, and field-by-field bit decoding for ConstructionCodec.
#include "features/plots/wire/construction_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace aoc::protocol::emit;

namespace {

bool guid_eq(const FIntrepidNetworkGUID& a, const FIntrepidNetworkGUID& b) {
    return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
}

}  // namespace

int main() {
    // Field constants cite net_function_table.inc: 527 (C>S request), 216 (S>C progress), 123 (S>C item feed), 96 (do interact).
    assert(ConstructionCodec::kProgressRequestField == 527);
    assert(ConstructionCodec::kProgressField == 216);
    assert(ConstructionCodec::kItemFeedField == 123);
    assert(ConstructionCodec::kDoInteractField == 96);
    assert(ConstructionCodec::kContributionWindowField == 262);

    // Status constants and their step / reopen relationship.
    assert(ConstructionCodec::kIcStatusFirst == 0x20000001u);
    assert(ConstructionCodec::kIcStatusStep == 0x18000000u);
    assert(ConstructionCodec::kIcStatusReopen == 0x08000001u);
    assert(ConstructionCodec::kIcStatusFirst - ConstructionCodec::kIcStatusStep == ConstructionCodec::kIcStatusReopen);

    // ic_status increments by kIcStatusStep for each update number and wraps to reopen at 0xFFFFFFFF.
    assert(ConstructionCodec::ic_status(0) == ConstructionCodec::kIcStatusFirst);
    assert(ConstructionCodec::ic_status(1) - ConstructionCodec::ic_status(0) == ConstructionCodec::kIcStatusStep);
    assert(ConstructionCodec::ic_status(2) - ConstructionCodec::ic_status(1) == ConstructionCodec::kIcStatusStep);
    assert(ConstructionCodec::ic_status(3) - ConstructionCodec::ic_status(2) == ConstructionCodec::kIcStatusStep);
    assert(ConstructionCodec::ic_status(100) - ConstructionCodec::ic_status(99) == ConstructionCodec::kIcStatusStep);
    assert(ConstructionCodec::ic_status(0xFFFFFFFFu) == ConstructionCodec::kIcStatusReopen);

    // ic_end_status advances status by kIcStatusStep + 3.
    assert(ConstructionCodec::ic_end_status(0) == ConstructionCodec::kIcStatusStep + 3);
    assert(ConstructionCodec::ic_end_status(ConstructionCodec::kIcStatusFirst) ==
           ConstructionCodec::kIcStatusFirst + ConstructionCodec::kIcStatusStep + 3);
    assert(ConstructionCodec::ic_end_status(0x12345678u) - 0x12345678u == ConstructionCodec::kIcStatusStep + 3);
    const uint32_t wrap_base = 0xFFFFFFFFu - ConstructionCodec::kIcStatusStep - 3;
    assert(ConstructionCodec::ic_end_status(wrap_base) == 0xFFFFFFFFu);

    // All nine parameters at their default serialize to exactly 9 zero bits.
    {
        BuildingConstructionProgress p;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 9);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 9; ++i) {
            assert(ue5::read_bits(data, len, at, 1) == 0);
        }
        assert(at == block.bit_pos());
    }

    // Isolated non-default parameters test field positions and prevent parameter swap mutations.
    {
        // 1. Only node non-zero: 1 present bit + 64 value bits + 8 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.node = 0x123456789ABCDEF0LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.node);
        for (int i = 0; i < 8; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 2. Only plot non-zero: 1 zero bit (node) + 65 bits (plot) + 7 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.plot = 0x0FEDCBA987654321LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.plot);
        for (int i = 0; i < 7; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 3. Only building_state non-zero: 2 zero bits + 1 present bit + 4 value bits + 6 zero bits = 13 bits.
        BuildingConstructionProgress p;
        p.building_state = 8;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 13);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 4) == 8);
        for (int i = 0; i < 6; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 4. Only building_state_time_end non-zero: 3 zero bits + 65 bits + 5 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.building_state_time_end = -1LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 3; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == -1LL);
        for (int i = 0; i < 5; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 5. Only project_time_end non-zero: 4 zero bits + 65 bits + 4 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.project_time_end = 9876543210LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 4; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.project_time_end);
        for (int i = 0; i < 4; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 6. Only expansion_slot non-zero: 5 zero bits + 65 bits + 3 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.expansion_slot = 1001LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 5; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.expansion_slot);
        for (int i = 0; i < 3; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 7. Only expansion non-zero: 6 zero bits + 65 bits + 2 zero bits = 73 bits.
        BuildingConstructionProgress p;
        p.expansion = 2002LL;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 73);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 6; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.expansion);
        for (int i = 0; i < 2; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 8. Only expansion_state non-zero: 7 zero bits + 1 present bit + 4 value bits + 1 zero bit = 13 bits.
        BuildingConstructionProgress p;
        p.expansion_state = 11;
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 13);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 7; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 4) == 11);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }
    {
        // 9. Only progress non-empty (1 item): 8 zero bits + 1 present bit + 16 bits count + 64 + 32 = 121 bits.
        BuildingConstructionProgress p;
        p.progress.push_back(NodeSummaryContribution{0x5555666677778888LL, 42});
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 121);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 8; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 16) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == 0x5555666677778888LL);
        assert(static_cast<uint32_t>(ue5::read_bits(data, len, at, 32)) == 42);
        assert(at == block.bit_pos());
    }

    // Enum limits: 0 is skipped, MAX and MAX + 1 emit 4 bits as specified.
    {
        for (const uint8_t state : {uint8_t{1}, uint8_t{8}, uint8_t{9}, uint8_t{15}}) {
            BuildingConstructionProgress p;
            p.building_state = state;
            const auto block = ConstructionCodec::progress(p);
            assert(block.bit_pos() == 13);
            const auto* data = block.data();
            const auto len = block.byte_size();
            size_t at = 2;
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_bits(data, len, at, 4) == (state & 0x0F));
        }

        for (const uint8_t xstate : {uint8_t{1}, uint8_t{11}, uint8_t{12}, uint8_t{15}}) {
            BuildingConstructionProgress p;
            p.expansion_state = xstate;
            const auto block = ConstructionCodec::progress(p);
            assert(block.bit_pos() == 13);
            const auto* data = block.data();
            const auto len = block.byte_size();
            size_t at = 7;
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_bits(data, len, at, 4) == (xstate & 0x0F));
        }
    }

    // Progress list preserves delivery order for multiple entries.
    {
        BuildingConstructionProgress p;
        p.progress.push_back(NodeSummaryContribution{100LL, 10});
        p.progress.push_back(NodeSummaryContribution{200LL, 20});
        p.progress.push_back(NodeSummaryContribution{300LL, 30});
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 8 + 1 + 16 + 3 * 96);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 8;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 16) == 3);
        for (size_t i = 0; i < p.progress.size(); ++i) {
            assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.progress[i].resource);
            assert(static_cast<uint32_t>(ue5::read_bits(data, len, at, 32)) == p.progress[i].quantity);
        }
        assert(at == block.bit_pos());
    }

    // Refusal path: progress list exceeding 0xFFFF elements throws std::invalid_argument.
    {
        BuildingConstructionProgress huge;
        huge.progress.resize(0x10000, NodeSummaryContribution{1LL, 1});
        bool caught = false;
        try {
            ConstructionCodec::progress(huge);
        } catch (const std::invalid_argument&) {
            caught = true;
        }
        assert(caught);
    }

    // All nine parameters non-default with int64 extremes: full round-trip verification.
    {
        BuildingConstructionProgress p;
        p.node = std::numeric_limits<int64_t>::min();
        p.plot = std::numeric_limits<int64_t>::max();
        p.building_state = 8;
        p.building_state_time_end = -1LL;
        p.project_time_end = std::numeric_limits<int64_t>::max();
        p.expansion_slot = std::numeric_limits<int64_t>::min();
        p.expansion = -1LL;
        p.expansion_state = 11;
        p.progress.push_back(NodeSummaryContribution{-1LL, 0});
        p.progress.push_back(NodeSummaryContribution{std::numeric_limits<int64_t>::max(), 0xFFFFFFFFU});

        // 65 + 65 + 5 + 65 + 65 + 65 + 65 + 5 + (1 + 16 + 2 * 96) = 609 bits
        const auto block = ConstructionCodec::progress(p);
        assert(block.bit_pos() == 6 * 65 + 2 * 5 + 1 + 16 + 2 * 96);  // 609 bits
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.node);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.plot);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 4) == 8);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.building_state_time_end);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.project_time_end);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.expansion_slot);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.expansion);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 4) == 11);

        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 16) == 2);
        for (size_t i = 0; i < p.progress.size(); ++i) {
            assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == p.progress[i].resource);
            assert(static_cast<uint32_t>(ue5::read_bits(data, len, at, 32)) == p.progress[i].quantity);
        }
        assert(at == block.bit_pos());
    }

    // item_feed: all zero parameters serialize to 4 bits of 0.
    {
        const auto block = ConstructionCodec::item_feed(0, 0, 0, 0);
        assert(block.bit_pos() == 4);
        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        for (int i = 0; i < 4; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());
    }

    // item_feed: parameter positions and parameter swap prevention.
    {
        // only node: 65 + 3 = 68 bits
        const auto b1 = ConstructionCodec::item_feed(10LL, 0, 0, 0);
        assert(b1.bit_pos() == 68);
        size_t at1 = 0;
        assert(ue5::read_bits(b1.data(), b1.byte_size(), at1, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(b1.data(), b1.byte_size(), at1, 64)) == 10LL);
        for (int i = 0; i < 3; ++i) assert(ue5::read_bits(b1.data(), b1.byte_size(), at1, 1) == 0);

        // only plot: 1 + 65 + 2 = 68 bits
        const auto b2 = ConstructionCodec::item_feed(0, 20LL, 0, 0);
        assert(b2.bit_pos() == 68);
        size_t at2 = 0;
        assert(ue5::read_bits(b2.data(), b2.byte_size(), at2, 1) == 0);
        assert(ue5::read_bits(b2.data(), b2.byte_size(), at2, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(b2.data(), b2.byte_size(), at2, 64)) == 20LL);
        for (int i = 0; i < 2; ++i) assert(ue5::read_bits(b2.data(), b2.byte_size(), at2, 1) == 0);

        // only building: 2 + 65 + 1 = 68 bits
        const auto b3 = ConstructionCodec::item_feed(0, 0, 30LL, 0);
        assert(b3.bit_pos() == 68);
        size_t at3 = 0;
        for (int i = 0; i < 2; ++i) assert(ue5::read_bits(b3.data(), b3.byte_size(), at3, 1) == 0);
        assert(ue5::read_bits(b3.data(), b3.byte_size(), at3, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(b3.data(), b3.byte_size(), at3, 64)) == 30LL);
        assert(ue5::read_bits(b3.data(), b3.byte_size(), at3, 1) == 0);

        // only item: 3 + 65 = 68 bits
        const auto b4 = ConstructionCodec::item_feed(0, 0, 0, 40LL);
        assert(b4.bit_pos() == 68);
        size_t at4 = 0;
        for (int i = 0; i < 3; ++i) assert(ue5::read_bits(b4.data(), b4.byte_size(), at4, 1) == 0);
        assert(ue5::read_bits(b4.data(), b4.byte_size(), at4, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(b4.data(), b4.byte_size(), at4, 64)) == 40LL);
    }

    // item_feed: all four parameters non-zero with int64 extremes.
    {
        const int64_t node = std::numeric_limits<int64_t>::min();
        const int64_t plot = std::numeric_limits<int64_t>::max();
        const int64_t building = -1LL;
        const int64_t item = 1LL;
        const auto block = ConstructionCodec::item_feed(node, plot, building, item);
        assert(block.bit_pos() == 4 * 65);
        size_t at = 0;
        const auto* data = block.data();
        const auto len = block.byte_size();
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == node);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == plot);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == building);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == item);
        assert(at == block.bit_pos());
    }

    // read_progress_request: omitted parameters yield 0.
    {
        // Both parameters omitted (2 bits: 00)
        BunchWriter w0;
        w0.write_bit(0);
        w0.write_bit(0);
        const auto req0 = ConstructionCodec::read_progress_request(w0.data(), 2, 0);
        assert(req0.has_value());
        assert(req0->node == 0 && req0->plot == 0);

        // Node present (65 bits), plot omitted (bit 65 = 0) -> 66 bits
        BunchWriter w1;
        w1.write_bit(1);
        w1.write_uint64(0x123456789ABCDEF0ULL);
        w1.write_bit(0);
        const auto req1 = ConstructionCodec::read_progress_request(w1.data(), 66, 0);
        assert(req1.has_value());
        assert(req1->node == 0x123456789ABCDEF0LL && req1->plot == 0);

        // Node omitted (bit 0 = 0), plot present (bit 1 = 1 + 64 bits) -> 66 bits
        BunchWriter w2;
        w2.write_bit(0);
        w2.write_bit(1);
        w2.write_uint64(0x0FEDCBA987654321ULL);
        const auto req2 = ConstructionCodec::read_progress_request(w2.data(), 66, 0);
        assert(req2.has_value());
        assert(req2->node == 0 && req2->plot == 0x0FEDCBA987654321LL);

        // Both present with signed int64 extremes (130 bits)
        BunchWriter w3;
        w3.write_bit(1);
        w3.write_uint64(static_cast<uint64_t>(std::numeric_limits<int64_t>::min()));
        w3.write_bit(1);
        w3.write_uint64(static_cast<uint64_t>(-1LL));
        const auto req3 = ConstructionCodec::read_progress_request(w3.data(), 130, 0);
        assert(req3.has_value());
        assert(req3->node == std::numeric_limits<int64_t>::min() && req3->plot == -1LL);

        // Non-zero position offset
        BunchWriter w_off;
        for (int i = 0; i < 7; ++i) w_off.write_bit(1);
        w_off.write_bit(1);
        w_off.write_uint64(42ULL);
        w_off.write_bit(1);
        w_off.write_uint64(99ULL);
        const auto req_off = ConstructionCodec::read_progress_request(w_off.data(), 7 + 130, 7);
        assert(req_off.has_value());
        assert(req_off->node == 42 && req_off->plot == 99);
    }

    // read_progress_request: payload truncation at every boundary returns nullopt.
    {
        BunchWriter full;
        full.write_bit(1);
        full.write_uint64(100ULL);
        full.write_bit(1);
        full.write_uint64(200ULL);

        for (size_t bits = 0; bits < 130; ++bits) {
            assert(!ConstructionCodec::read_progress_request(full.data(), bits, 0).has_value());
        }
        assert(ConstructionCodec::read_progress_request(full.data(), 130, 0).has_value());

        // Single omitted parameter with missing second parameter
        const uint8_t one_zero = 0;
        assert(!ConstructionCodec::read_progress_request(&one_zero, 1, 0).has_value());
    }

    // contribution_window: defaults for int64s and empty cost_ids emit 134 bits.
    {
        ConstructionCodec::ContributionWindow w;
        w.npc = FIntrepidNetworkGUID{994552, 11, 820782807};
        w.node = 0;
        w.plot = 0;
        w.building = 0;
        w.end_time = 0;
        w.cost_ids = {};
        // 1 (npc present) + 128 (guid) + 4 * 1 (omitted int64s) + 1 (empty cost_ids) = 134 bits
        const auto block = ConstructionCodec::contribution_window(w);
        assert(block.bit_pos() == 134);

        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        const auto read_npc = read_intrepid_guid(data, len, at);
        assert(guid_eq(read_npc, w.npc));
        for (int i = 0; i < 4; ++i) assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == block.bit_pos());

        const auto back = ConstructionCodec::read_contribution_window(block.data(), block.bit_pos(), 0);
        assert(back.has_value());
        assert(guid_eq(back->npc, w.npc));
        assert(back->node == 0 && back->plot == 0 && back->building == 0 && back->end_time == 0);
        assert(back->cost_ids.empty());
    }

    // contribution_window: parameter positions and ordering.
    {
        const FIntrepidNetworkGUID npc{1, 2, 3};
        // only node: 129 + 65 + 3 + 1 = 198 bits
        ConstructionCodec::ContributionWindow w1;
        w1.npc = npc;
        w1.node = 111LL;
        const auto b1 = ConstructionCodec::contribution_window(w1);
        assert(b1.bit_pos() == 198);
        const auto r1 = ConstructionCodec::read_contribution_window(b1.data(), b1.bit_pos(), 0);
        assert(r1.has_value() && r1->node == 111LL && r1->plot == 0 && r1->building == 0 && r1->end_time == 0);

        // only plot
        ConstructionCodec::ContributionWindow w2;
        w2.npc = npc;
        w2.plot = 222LL;
        const auto b2 = ConstructionCodec::contribution_window(w2);
        assert(b2.bit_pos() == 198);
        const auto r2 = ConstructionCodec::read_contribution_window(b2.data(), b2.bit_pos(), 0);
        assert(r2.has_value() && r2->node == 0 && r2->plot == 222LL && r2->building == 0 && r2->end_time == 0);

        // only building
        ConstructionCodec::ContributionWindow w3;
        w3.npc = npc;
        w3.building = 333LL;
        const auto b3 = ConstructionCodec::contribution_window(w3);
        assert(b3.bit_pos() == 198);
        const auto r3 = ConstructionCodec::read_contribution_window(b3.data(), b3.bit_pos(), 0);
        assert(r3.has_value() && r3->node == 0 && r3->plot == 0 && r3->building == 333LL && r3->end_time == 0);

        // only end_time
        ConstructionCodec::ContributionWindow w4;
        w4.npc = npc;
        w4.end_time = 444LL;
        const auto b4 = ConstructionCodec::contribution_window(w4);
        assert(b4.bit_pos() == 198);
        const auto r4 = ConstructionCodec::read_contribution_window(b4.data(), b4.bit_pos(), 0);
        assert(r4.has_value() && r4->node == 0 && r4->plot == 0 && r4->building == 0 && r4->end_time == 444LL);
    }

    // contribution_window: int64 extremes and multiple cost_ids round trip.
    {
        ConstructionCodec::ContributionWindow w;
        w.npc = FIntrepidNetworkGUID{0xFFFFFFFFFFFFFFFFULL, 0xAAAAAAAAU, 0x55555555U};
        w.node = std::numeric_limits<int64_t>::min();
        w.plot = std::numeric_limits<int64_t>::max();
        w.building = -1LL;
        w.end_time = 123456789LL;
        w.cost_ids.push_back(std::numeric_limits<int64_t>::min());
        w.cost_ids.push_back(-1LL);
        w.cost_ids.push_back(0LL);
        w.cost_ids.push_back(1LL);
        w.cost_ids.push_back(std::numeric_limits<int64_t>::max());

        // 129 + 4 * 65 + 1 + 16 + 5 * 64 = 726 bits
        const auto block = ConstructionCodec::contribution_window(w);
        assert(block.bit_pos() == 726);

        const auto back = ConstructionCodec::read_contribution_window(block.data(), block.bit_pos(), 0);
        assert(back.has_value());
        assert(guid_eq(back->npc, w.npc));
        assert(back->node == w.node && back->plot == w.plot && back->building == w.building && back->end_time == w.end_time);
        assert(back->cost_ids == w.cost_ids);
    }

    // read_contribution_window: omitted NPC returns default guid.
    {
        BunchWriter w_none;
        for (int i = 0; i < 6; ++i) w_none.write_bit(0);
        for (size_t bits = 0; bits < 6; ++bits) {
            assert(!ConstructionCodec::read_contribution_window(w_none.data(), bits, 0).has_value());
        }
        const auto cw = ConstructionCodec::read_contribution_window(w_none.data(), 6, 0);
        assert(cw.has_value());
        assert(cw->npc.is_default());
        assert(cw->node == 0 && cw->plot == 0 && cw->building == 0 && cw->end_time == 0);
        assert(cw->cost_ids.empty());
    }

    // read_contribution_window: truncation at boundaries returns nullopt.
    {
        BunchWriter w_npc;
        w_npc.write_bit(1);
        write_intrepid_guid(w_npc, FIntrepidNetworkGUID{10, 20, 30});
        for (int i = 0; i < 4; ++i) w_npc.write_bit(0);
        w_npc.write_bit(0);
        assert(w_npc.bit_pos() == 134);

        for (size_t bits = 0; bits < 134; ++bits) {
            assert(!ConstructionCodec::read_contribution_window(w_npc.data(), bits, 0).has_value());
        }
        assert(ConstructionCodec::read_contribution_window(w_npc.data(), 134, 0).has_value());
    }

    // contribution_window: cost_ids size exceeding 0xFFFF throws std::invalid_argument.
    {
        ConstructionCodec::ContributionWindow huge;
        huge.cost_ids.resize(0x10000, 1LL);
        bool caught = false;
        try {
            ConstructionCodec::contribution_window(huge);
        } catch (const std::invalid_argument&) {
            caught = true;
        }
        assert(caught);
    }

    // do_interact: verifies 259-bit fixed layout and distinction between source and interactable.
    {
        const FIntrepidNetworkGUID source{0x123456789ABCDEF0ULL, 42, 999};
        const FIntrepidNetworkGUID interactable{0xFEDCBA9876543210ULL, 100, 777};
        const auto block = ConstructionCodec::do_interact(source, interactable);
        assert(block.bit_pos() == 259);

        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;

        assert(ue5::read_bits(data, len, at, 1) == 1);
        const auto read_src = read_intrepid_guid(data, len, at);
        assert(guid_eq(read_src, source));

        assert(ue5::read_bits(data, len, at, 1) == 1);
        const auto read_target = read_intrepid_guid(data, len, at);
        assert(guid_eq(read_target, interactable));

        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(at == 259);
        assert(at == block.bit_pos());
    }

    // do_interact: default GUIDs round trip.
    {
        const FIntrepidNetworkGUID zero{};
        const auto block = ConstructionCodec::do_interact(zero, zero);
        assert(block.bit_pos() == 259);
        size_t at = 0;
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 1) == 1);
        const auto read_src = read_intrepid_guid(block.data(), block.byte_size(), at);
        assert(read_src.is_default());
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 1) == 1);
        const auto read_target = read_intrepid_guid(block.data(), block.byte_size(), at);
        assert(read_target.is_default());
        assert(ue5::read_bits(block.data(), block.byte_size(), at, 1) == 0);
        assert(at == block.bit_pos());
    }

    // ic_update: field-by-field bit decoding with clear_interacting_player true and false.
    {
        const FIntrepidNetworkGUID ic{994554, 11, 820782807};
        const uint32_t status = 0x50000001u;

        // With clear_interacting_player = true (364 bits total, 217 bits body)
        {
            const auto block = ConstructionCodec::ic_update(ic, status, true);
            assert(block.bit_pos() == 364);
            const auto* data = block.data();
            const auto len = block.byte_size();
            size_t at = 0;

            // Block header
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_bits(data, len, at, 1) == 0);
            assert(ue5::read_bits(data, len, at, 64) == ic.ObjectId);
            assert(ue5::read_bits(data, len, at, 32) == ic.ServerId);
            assert(ue5::read_bits(data, len, at, 32) == ic.Randomizer);
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_sip(data, len, at) == 217);

            // Block body
            assert(ue5::read_bits(data, len, at, 1) == 0);
            assert(ue5::read_sip(data, len, at) == 3);
            assert(ue5::read_bits(data, len, at, 16) == 4);
            assert(ue5::read_sip(data, len, at) == 1);
            assert(ue5::read_bits(data, len, at, 32) == status);
            assert(ue5::read_sip(data, len, at) == 3);
            const auto null_guid = read_intrepid_guid(data, len, at);
            assert(null_guid.is_default());
            assert(ue5::read_sip(data, len, at) == 0);
            assert(ue5::read_sip(data, len, at) == 0);
            assert(at == block.bit_pos());
        }

        // With clear_interacting_player = false (220 bits total, 81 bits body)
        {
            const auto block = ConstructionCodec::ic_update(ic, status, false);
            assert(block.bit_pos() == 220);
            const auto* data = block.data();
            const auto len = block.byte_size();
            size_t at = 0;

            // Block header
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_bits(data, len, at, 1) == 0);
            assert(ue5::read_bits(data, len, at, 64) == ic.ObjectId);
            assert(ue5::read_bits(data, len, at, 32) == ic.ServerId);
            assert(ue5::read_bits(data, len, at, 32) == ic.Randomizer);
            assert(ue5::read_bits(data, len, at, 1) == 1);
            assert(ue5::read_sip(data, len, at) == 81);

            // Block body
            assert(ue5::read_bits(data, len, at, 1) == 0);
            assert(ue5::read_sip(data, len, at) == 3);
            assert(ue5::read_bits(data, len, at, 16) == 4);
            assert(ue5::read_sip(data, len, at) == 1);
            assert(ue5::read_bits(data, len, at, 32) == status);
            assert(ue5::read_sip(data, len, at) == 0);
            assert(ue5::read_sip(data, len, at) == 0);
            assert(at == block.bit_pos());
        }

        // Edge statuses: 0 and 0xFFFFFFFF
        for (const uint32_t edge_status : {0u, 0xFFFFFFFFu}) {
            const auto block = ConstructionCodec::ic_update(ic, edge_status, false);
            assert(block.bit_pos() == 220);
            size_t at = 139 + 1 + 8 + 16 + 8;
            assert(ue5::read_bits(block.data(), block.byte_size(), at, 32) == edge_status);
        }
    }

    // Channel lifecycle drive and ic_end state decode.
    {
        const FIntrepidNetworkGUID ic{994554, 11, 820782807};
        const FIntrepidNetworkGUID pawn{1017926, 11, 820782807};

        // Drive channel sequence: reopen -> first -> tick1 -> tick2 -> end
        const uint32_t reopen_status = ConstructionCodec::kIcStatusReopen;
        assert(reopen_status == 0x08000001u);

        const uint32_t s0 = ConstructionCodec::ic_status(0);
        const auto up0 = ConstructionCodec::ic_update(ic, s0, true);
        assert(up0.bit_pos() == 364);

        const uint32_t s1 = ConstructionCodec::ic_status(1);
        const auto up1 = ConstructionCodec::ic_update(ic, s1, false);
        assert(up1.bit_pos() == 220);

        const uint32_t s2 = ConstructionCodec::ic_status(2);
        const auto up2 = ConstructionCodec::ic_update(ic, s2, false);
        assert(up2.bit_pos() == 220);

        const uint32_t end_status = ConstructionCodec::ic_end_status(s2);
        assert(end_status == s2 + ConstructionCodec::kIcStatusStep + 3);

        StateMap visible_map;
        visible_map.array_key = 18;
        visible_map.base = 17;
        visible_map.deleted.push_back(42);
        StateMapItem item;
        item.replication_id = 5;
        item.key = 0;
        const std::array<uint32_t, 4> viewer{1, 2, 3, 4};
        item.entries.emplace_back(viewer, false);
        visible_map.items.push_back(item);

        const auto end_block = ConstructionCodec::ic_end(ic, end_status, pawn, visible_map);

        // Header check with ue5 readers
        const auto* data = end_block.data();
        const auto len = end_block.byte_size();
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 64) == ic.ObjectId);
        assert(ue5::read_bits(data, len, at, 32) == ic.ServerId);
        assert(ue5::read_bits(data, len, at, 32) == ic.Randomizer);
        assert(ue5::read_bits(data, len, at, 1) == 1);
        const auto payload_bits = ue5::read_sip(data, len, at);
        assert(payload_bits > 0);

        // Align body bits and decode with NpcInteractableCodec::read
        BunchWriter body_copy;
        body_copy.write_bit_range(data, at, payload_bits);
        at += payload_bits;
        assert(at == end_block.bit_pos());

        const auto parsed = NpcInteractableCodec::read(body_copy.data(), body_copy.bit_pos(), true);
        assert(parsed.has_value());
        assert(parsed->effect_count.has_value() && *parsed->effect_count == 4);
        assert(parsed->effect_statuses.count(0) == 1);
        const auto& eff0 = parsed->effect_statuses.at(0);
        assert(eff0.status.has_value() && *eff0.status == end_status);
        assert(eff0.interacting_player.has_value() && guid_eq(*eff0.interacting_player, pawn));
        assert(parsed->channeling.has_value() && parsed->channeling->empty());
        assert(parsed->visible.has_value());
        assert((*parsed->visible == visible_map));
    }

    std::cout << "test_construction_codec_edges: all checks passed\n";
    return 0;
}
