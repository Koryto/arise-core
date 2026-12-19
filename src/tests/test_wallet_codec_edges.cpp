// The layout these edge cases run against is cited in src/tests/test_wallet_codec.cpp
// (docs/trading.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edges of the wallet codec: boundary keys, value limits, SIP lengths, 64-currency limit, and wire decoding.
#include "protocol/emit/wallet_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

using namespace aoc::protocol::emit;

int main() {
    // ---- 1. Constants and Entry equality -------------------------------------
    // kCurrenciesField is field 27 in UOwnerInfoComponent, kFieldMax is 33
    // (classes.hpp:56895-56932), and kCopper is CurrencyDef 0x5429e4107d6e0000.
    assert(WalletCodec::kCurrenciesField == 27);
    assert(WalletCodec::kFieldMax == 33);
    assert(WalletCodec::kCopper == 0x5429e4107d6e0000ULL);

    // Entry default member values and default equality operator.
    const WalletCodec::Entry def_entry;
    assert(def_entry.replication_id == 0 && def_entry.amount == 0 && def_entry.currency == 0);
    const WalletCodec::Entry entry_a{1, 100, WalletCodec::kCopper};
    const WalletCodec::Entry entry_b{1, 100, WalletCodec::kCopper};
    const WalletCodec::Entry entry_c{2, 100, WalletCodec::kCopper};
    assert((entry_a == entry_b));
    assert(!(entry_a == entry_c));

    // ---- 2. Refusals and boundaries for field() and block() ------------------
    // An array_key of 0 is rejected; 1 is the lowest valid positive int32.
    {
        bool threw = false;
        try {
            WalletCodec::field(0, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }
    const auto f_min_key = WalletCodec::field(1, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(f_min_key.bit_pos() == 310);

    // 0x7fffffff is the maximum valid positive int32 key; 0x80000000 and UINT32_MAX are rejected.
    const auto f_max_key = WalletCodec::field(0x7fffffffu, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(f_max_key.bit_pos() == 310);
    {
        bool threw = false;
        try {
            WalletCodec::field(0x80000000u, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }
    {
        bool threw = false;
        try {
            WalletCodec::field(0xffffffffu, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // A delta with an empty changed vector is refused.
    {
        bool threw = false;
        try {
            WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // A zero replication_id is refused; replication_id 1 and UINT32_MAX are accepted.
    {
        bool threw = false;
        try {
            WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{{0, 100, WalletCodec::kCopper}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }
    const auto f_max_rep = WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{{0xffffffffu, 100, WalletCodec::kCopper}});
    assert(f_max_rep.bit_pos() == 310);

    // A zero currency record is refused; currency 1 is accepted as the lowest non-zero Key.
    {
        bool threw = false;
        try {
            WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{{1, 100, 0ULL}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }
    const auto f_min_curr = WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{{1, 100, 1ULL}});
    assert(f_min_curr.bit_pos() == 310);

    // block() refuses an uninitialized ObjectId even if ServerId/Randomizer are non-zero.
    {
        bool threw = false;
        try {
            WalletCodec::block(FIntrepidNetworkGUID{0, 42, 99}, 2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // ObjectId 1 and UINT64_MAX are accepted boundaries.
    const auto b_min_id = WalletCodec::block(FIntrepidNetworkGUID{1, 42, 99}, 2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(b_min_id.bit_pos() == 457);
    const auto b_max_id = WalletCodec::block(FIntrepidNetworkGUID{0xffffffffffffffffULL, 42, 99}, 2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(b_max_id.bit_pos() == 457);

    // uint64_t GUID overload produces the same bitstream as FIntrepidNetworkGUID{id, 0, 0}.
    const auto b_u64_min = WalletCodec::block(uint64_t{1}, 2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    const auto b_guid_min = WalletCodec::block(FIntrepidNetworkGUID{1, 0, 0}, 2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(b_u64_min.bit_pos() == 457 && b_guid_min.bit_pos() == 457);
    assert(b_u64_min.bytes() == b_guid_min.bytes());

    // ---- 3. Value and Key edges: zero, max u64, negative and large keys -----
    // Five entries: zero amount, UINT64_MAX amount, negative i64 key (-1),
    // maximum positive i64 key (INT64_MAX), and minimum negative i64 key (INT64_MIN).
    const std::vector<WalletCodec::Entry> edge_entries{
        {1, 0ULL, WalletCodec::kCopper},
        {2, 0xffffffffffffffffULL, WalletCodec::kCopper},
        {3, 50ULL, static_cast<uint64_t>(int64_t(-1))},
        {4, 75ULL, 0x7fffffffffffffffULL},
        {5, 100ULL, 0x8000000000000000ULL},
    };
    // Payload: 129 header bits + 5 * 160 = 929 bits. SIP(929) takes 2 bytes (16 bits).
    // Total field bits: 5 (SerializeInt) + 16 (SIP) + 929 = 950 bits.
    const auto edge_fld = WalletCodec::field(10, 9, edge_entries);
    assert(edge_fld.bit_pos() == 950);
    {
        const auto* data = edge_fld.data();
        const size_t len = edge_fld.byte_size();
        size_t at = 0;
        assert(ue5::read_serialize_int(data, len, at, WalletCodec::kFieldMax) == WalletCodec::kCurrenciesField);
        assert(ue5::read_sip(data, len, at) == 929);
        const size_t p_start = at;
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 32) == 10);
        assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == 9);
        assert(ue5::read_bits(data, len, at, 32) == 0);
        assert(ue5::read_bits(data, len, at, 32) == 5);

        // Entry 1: amount 0
        assert(ue5::read_bits(data, len, at, 32) == 1);
        assert(ue5::read_bits(data, len, at, 64) == 0ULL);
        assert(ue5::read_bits(data, len, at, 64) == WalletCodec::kCopper);

        // Entry 2: amount UINT64_MAX
        assert(ue5::read_bits(data, len, at, 32) == 2);
        assert(ue5::read_bits(data, len, at, 64) == 0xffffffffffffffffULL);
        assert(ue5::read_bits(data, len, at, 64) == WalletCodec::kCopper);

        // Entry 3: negative currency Key -1
        assert(ue5::read_bits(data, len, at, 32) == 3);
        assert(ue5::read_bits(data, len, at, 64) == 50ULL);
        assert(static_cast<int64_t>(ue5::read_bits(data, len, at, 64)) == -1LL);

        // Entry 4: maximum positive i64 currency Key
        assert(ue5::read_bits(data, len, at, 32) == 4);
        assert(ue5::read_bits(data, len, at, 64) == 75ULL);
        assert(ue5::read_bits(data, len, at, 64) == 0x7fffffffffffffffULL);

        // Entry 5: minimum negative i64 currency Key
        assert(ue5::read_bits(data, len, at, 32) == 5);
        assert(ue5::read_bits(data, len, at, 64) == 100ULL);
        assert(ue5::read_bits(data, len, at, 64) == 0x8000000000000000ULL);

        assert(at - p_start == 929);
        assert(at == edge_fld.bit_pos());

        const auto read_back = WalletCodec::read_field(data, len, 0, edge_fld.bit_pos());
        assert(read_back.has_value());
        assert(read_back->array_key == 10 && read_back->base_key == 9);
        assert(read_back->changed.size() == 5);
        assert((read_back->changed[0] == edge_entries[0]));
        assert((read_back->changed[1] == edge_entries[1]));
        assert((read_back->changed[2] == edge_entries[2]));
        assert((read_back->changed[3] == edge_entries[3]));
        assert((read_back->changed[4] == edge_entries[4]));
    }

    // ---- 4. Replication keys at limits and wrap transitions ------------------
    // Wrap transition: array_key wraps around to 1 against previous base_key 0x7fffffff.
    {
        const auto wrap_fld = WalletCodec::field(1, 0x7fffffff, std::vector<WalletCodec::Entry>{{1, 500, WalletCodec::kCopper}});
        assert(wrap_fld.bit_pos() == 310);
        size_t at = 5 + 16 + 1; // skip SerializeInt(5), SIP(16), lead bit(1)
        assert(ue5::read_bits(wrap_fld.data(), wrap_fld.byte_size(), at, 32) == 1);
        assert(static_cast<int32_t>(ue5::read_bits(wrap_fld.data(), wrap_fld.byte_size(), at, 32)) == 0x7fffffff);
        const auto read_wrap = WalletCodec::read_field(wrap_fld.data(), wrap_fld.byte_size(), 0, wrap_fld.bit_pos());
        assert(read_wrap && read_wrap->array_key == 1 && read_wrap->base_key == 0x7fffffff);
    }

    // Negative base_key: base_key = -1 preserved through serialization.
    {
        const auto neg_base = WalletCodec::field(1, -1, std::vector<WalletCodec::Entry>{{1, 500, WalletCodec::kCopper}});
        assert(neg_base.bit_pos() == 310);
        size_t at = 5 + 16 + 1 + 32; // skip index, SIP, lead, array_key
        assert(static_cast<int32_t>(ue5::read_bits(neg_base.data(), neg_base.byte_size(), at, 32)) == -1);
        const auto read_neg = WalletCodec::read_field(neg_base.data(), neg_base.byte_size(), 0, neg_base.bit_pos());
        assert(read_neg && read_neg->array_key == 1 && read_neg->base_key == -1);
    }

    // Extreme negative base_key: INT32_MIN (-2147483648) against upper array_key 0x7fffffff.
    {
        const auto min_base = WalletCodec::field(0x7fffffffu, static_cast<int32_t>(0x80000000u), std::vector<WalletCodec::Entry>{{1, 500, WalletCodec::kCopper}});
        assert(min_base.bit_pos() == 310);
        size_t at = 5 + 16 + 1;
        assert(ue5::read_bits(min_base.data(), min_base.byte_size(), at, 32) == 0x7fffffffu);
        assert(static_cast<int32_t>(ue5::read_bits(min_base.data(), min_base.byte_size(), at, 32)) == static_cast<int32_t>(0x80000000u));
        const auto read_min = WalletCodec::read_field(min_base.data(), min_base.byte_size(), 0, min_base.bit_pos());
        assert(read_min && read_min->array_key == 0x7fffffffu && read_min->base_key == static_cast<int32_t>(0x80000000u));
    }

    // ---- 5. Field-by-field decode of block() with ue5 readers ----------------
    // Subobject block with distinct non-zero GUID fields, verified bit-by-bit.
    {
        const FIntrepidNetworkGUID owner{0xABCDEF0123456789ULL, 0x13579BDFu, 0x2468ACE0u};
        constexpr uint64_t kNodeCurrency = 0x5429e4be54e80001ULL;
        const std::vector<WalletCodec::Entry> entries_2{
            {1, 1000, WalletCodec::kCopper},
            {2, 25, kNodeCurrency},
        };
        // Payload: 129 + 160 * 2 = 449 bits. Fields: 5 + 16 + 449 = 470 bits.
        // Block: 1 + 1 + 128 + 1 + 16 + 470 = 617 bits.
        const auto blk = WalletCodec::block(owner, 15, 14, entries_2);
        assert(blk.bit_pos() == 617);
        const auto* data = blk.data();
        const size_t len = blk.byte_size();
        size_t at = 0;

        // Custom delta bit (0) and subobject bit (0)
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_bits(data, len, at, 1) == 0);

        // 128-bit NetGUID: obj_lo, obj_hi, server_id, randomizer
        const uint32_t obj_lo = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint32_t obj_hi = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint64_t obj_id = static_cast<uint64_t>(obj_lo) | (static_cast<uint64_t>(obj_hi) << 32);
        assert(obj_id == owner.ObjectId);
        assert(ue5::read_bits(data, len, at, 32) == owner.ServerId);
        assert(ue5::read_bits(data, len, at, 32) == owner.Randomizer);

        // Stably named bit (1) and SIP length of fields payload (470 bits, 2 bytes)
        assert(ue5::read_bits(data, len, at, 1) == 1);
        const auto field_bits = ue5::read_sip(data, len, at);
        assert(field_bits == 470);
        const size_t field_start = at;

        // Currencies field index (27, 5 bits) and SIP length of delta payload (449 bits, 2 bytes)
        assert(ue5::read_serialize_int(data, len, at, WalletCodec::kFieldMax) == WalletCodec::kCurrenciesField);
        const auto payload_bits = ue5::read_sip(data, len, at);
        assert(payload_bits == 449);
        const size_t payload_start = at;

        // Fast map delta header: lead bit 1, array_key, base_key, 0 deleted, 2 changed
        assert(ue5::read_bits(data, len, at, 1) == 1);
        assert(ue5::read_bits(data, len, at, 32) == 15);
        assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == 14);
        assert(ue5::read_bits(data, len, at, 32) == 0);
        assert(ue5::read_bits(data, len, at, 32) == 2);

        // Entry 1
        assert(ue5::read_bits(data, len, at, 32) == 1);
        assert(ue5::read_bits(data, len, at, 64) == 1000ULL);
        assert(ue5::read_bits(data, len, at, 64) == WalletCodec::kCopper);

        // Entry 2
        assert(ue5::read_bits(data, len, at, 32) == 2);
        assert(ue5::read_bits(data, len, at, 64) == 25ULL);
        assert(ue5::read_bits(data, len, at, 64) == kNodeCurrency);

        assert(at - payload_start == payload_bits);
        assert(at - field_start == field_bits);
        assert(at == blk.bit_pos());

        // Decode field from block starting at field_start
        const auto read_blk_field = WalletCodec::read_field(data, len, field_start, blk.bit_pos());
        assert(read_blk_field.has_value());
        assert(read_blk_field->array_key == 15 && read_blk_field->base_key == 14);
        assert(read_blk_field->changed.size() == 2);
        assert((read_blk_field->changed[0] == entries_2[0]));
        assert((read_blk_field->changed[1] == entries_2[1]));
    }

    // ---- 6. Many currencies: 64 entries capacity boundary and refusal at 65 --
    // read_field accepts up to 64 changed entries (*changed > 64 rejects).
    {
        std::vector<WalletCodec::Entry> entries_64;
        entries_64.reserve(64);
        for (uint32_t i = 1; i <= 64; ++i) {
            entries_64.push_back({i, static_cast<uint64_t>(i * 10), static_cast<uint64_t>(0x1000 + i)});
        }
        // Payload: 129 + 160 * 64 = 10369 bits. SIP(10369) takes 2 bytes (16 bits).
        // Field: 5 + 16 + 10369 = 10390 bits.
        const auto fld_64 = WalletCodec::field(50, 49, entries_64);
        assert(fld_64.bit_pos() == 10390);

        const auto read_64 = WalletCodec::read_field(fld_64.data(), fld_64.byte_size(), 0, fld_64.bit_pos());
        assert(read_64.has_value());
        assert(read_64->array_key == 50 && read_64->base_key == 49);
        assert(read_64->changed.size() == 64);
        assert((read_64->changed[0] == entries_64[0]));
        assert((read_64->changed[63] == entries_64[63]));

        // Exactly 65 entries: field() encodes it, but read_field rejects it (*changed > 64).
        auto entries_65 = entries_64;
        entries_65.push_back({65, 650ULL, 0x1041ULL});
        const auto fld_65 = WalletCodec::field(50, 49, entries_65);
        assert(fld_65.bit_pos() == 10390 + 160);
        const auto read_65 = WalletCodec::read_field(fld_65.data(), fld_65.byte_size(), 0, fld_65.bit_pos());
        assert(!read_65.has_value());
    }

    // ---- 7. read_field wire refusal branches ---------------------------------
    const auto valid_fld = WalletCodec::field(2, 0, std::vector<WalletCodec::Entry>{{1, 100, WalletCodec::kCopper}});
    assert(valid_fld.bit_pos() == 310);

    // Truncated index: fewer than 5 bits available.
    assert(!WalletCodec::read_field(valid_fld.data(), valid_fld.byte_size(), 0, 4).has_value());

    // Wrong field index: 28 instead of kCurrenciesField (27).
    {
        auto bad_index = valid_fld.bytes();
        // Index is first 5 bits; replace with 28 (binary 11100 = 0x1c)
        bad_index[0] = static_cast<uint8_t>((bad_index[0] & ~0x1Fu) | 28u);
        assert(!WalletCodec::read_field(bad_index.data(), bad_index.size(), 0, 310).has_value());
    }

    // Truncated SIP: fewer than 8 bits remaining after the 5-bit index.
    assert(!WalletCodec::read_field(valid_fld.data(), valid_fld.byte_size(), 0, 12).has_value());

    // Payload size exceeds available buffer boundary.
    assert(!WalletCodec::read_field(valid_fld.data(), valid_fld.byte_size(), 0, 309).has_value());
    assert(!WalletCodec::read_field(valid_fld.data(), valid_fld.byte_size(), 0, 200).has_value());

    // Lead bit is 0 instead of 1 (delta struct bit at bit offset 21).
    {
        auto bad_lead = valid_fld.bytes();
        bad_lead[2] = static_cast<uint8_t>(bad_lead[2] & ~(1u << 5)); // bit 21 in byte 2
        assert(!WalletCodec::read_field(bad_lead.data(), bad_lead.size(), 0, 310).has_value());
    }

    // Truncated header: buffer cuts off midway through the 128-bit payload header.
    assert(!WalletCodec::read_field(valid_fld.data(), valid_fld.byte_size(), 0, 21 + 64).has_value());

    // Non-zero deleted count: bit 86 set to 1.
    {
        auto bad_deleted = valid_fld.bytes();
        bad_deleted[10] = static_cast<uint8_t>(bad_deleted[10] | (1u << 6)); // bit 86 in byte 10
        assert(!WalletCodec::read_field(bad_deleted.data(), bad_deleted.size(), 0, 310).has_value());
    }

    // Truncated entry fields in loop: payload declared length cuts off entry fields.
    {
        BunchWriter bad_entry;
        bad_entry.write_serialize_int(WalletCodec::kCurrenciesField, WalletCodec::kFieldMax);
        bad_entry.write_sip(150); // claims 150 bits (129 header + 21 bits of entry)
        bad_entry.write_bit(1);
        bad_entry.write_uint32(2);
        bad_entry.write_int32(0);
        bad_entry.write_uint32(0);
        bad_entry.write_uint32(1); // changed = 1
        bad_entry.write_bits(0x1234, 21); // incomplete 21 bits
        assert(!WalletCodec::read_field(bad_entry.data(), bad_entry.byte_size(), 0, bad_entry.bit_pos()).has_value());
    }

    // Trailing payload bits: payload size says 290 bits, but 1 entry finishes at 289 bits.
    {
        BunchWriter trailing;
        trailing.write_serialize_int(WalletCodec::kCurrenciesField, WalletCodec::kFieldMax);
        trailing.write_sip(290); // 290 bits declared, but 1 entry uses 289 bits
        trailing.write_bit(1);
        trailing.write_uint32(2);
        trailing.write_int32(0);
        trailing.write_uint32(0);
        trailing.write_uint32(1);
        trailing.write_uint32(1);
        trailing.write_uint64(500);
        trailing.write_uint64(WalletCodec::kCopper);
        trailing.write_bit(0); // 290th bit
        assert(!WalletCodec::read_field(trailing.data(), trailing.byte_size(), 0, trailing.bit_pos()).has_value());
    }

    std::cout << "test_wallet_codec_edges: ok\n";
    return 0;
}
