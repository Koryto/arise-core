// The float array delta carrying shields on a character's stats component.
#include "protocol/emit/stat_float_array_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using aoc::protocol::emit::StatFloatArrayCodec;
using aoc::protocol::emit::StatFloatArrayEntry;
using aoc::protocol::emit::StatFloatArrayValue;

int main() {
    // An entry of two values decoded field by field with ue5 readers matches all inputs.
    {
        const uint64_t component_guid = 0x10000fe;
        const uint32_t array_key = 42;
        const uint32_t item_id = 101;

        StatFloatArrayEntry entry;
        entry.record_id = 0x5429e616d8a4179eULL;  // TempHealth stat record definition
        entry.values.push_back({
            {0x11111111, 0x22222222, 0x33333333, 0x44444444},
            100.0f,
            75.5f,
            25.0f,
        });
        entry.values.push_back({
            {0x55555555, 0x66666666, 0x77777777, 0x88888888},
            200.0f,
            150.25f,
            50.0f,
        });

        const auto block = StatFloatArrayCodec::stat_values(component_guid, array_key, item_id, entry);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 0;

        // Subobject content block header
        assert(ue5::read_bits(data, len, at, 1) == 0);   // custom delta (rep_layout == 0)
        assert(ue5::read_bits(data, len, at, 1) == 0);   // subobject (not actor)
        assert(ue5::read_bits(data, len, at, 64) == component_guid);
        assert(ue5::read_bits(data, len, at, 32) == 0);  // server_id == 0
        assert(ue5::read_bits(data, len, at, 32) == 0);  // randomizer == 0
        assert(ue5::read_bits(data, len, at, 1) == 1);   // stably named subobject

        // Component fields block
        const auto fields_len = ue5::read_sip(data, len, at);
        const auto fields_start = at;
        assert(ue5::read_serialize_int(data, len, at, StatFloatArrayCodec::kFieldMax)
               == StatFloatArrayCodec::kOwnerField);
        assert(StatFloatArrayCodec::kOwnerField == 7);
        assert(StatFloatArrayCodec::kFieldMax == 23);

        const auto delta_len = ue5::read_sip(data, len, at);
        const auto delta_start = at;
        assert(ue5::read_bits(data, len, at, 1) == 0);   // legacy fast array path bit

        // Fast array delta header
        assert(ue5::read_bits(data, len, at, 32) == array_key);
        assert(ue5::read_bits(data, len, at, 32) == array_key - 1);
        assert(ue5::read_bits(data, len, at, 32) == 0);  // 0 deleted items
        assert(ue5::read_bits(data, len, at, 32) == 1);  // 1 changed item
        assert(ue5::read_bits(data, len, at, 32) == item_id);

        // Fast array item payload: record_id and 16-bit count
        assert(ue5::read_bits(data, len, at, 64) == entry.record_id);
        assert(ue5::read_bits(data, len, at, 16) == entry.values.size());

        for (const auto& expected : entry.values) {
            for (const auto expected_word : expected.guid) {
                assert(ue5::read_bits(data, len, at, 32) == expected_word);
            }

            const auto raw_base = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            float base = 0;
            std::memcpy(&base, &raw_base, sizeof(base));
            assert(base == expected.base);

            const auto raw_val = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            float val = 0;
            std::memcpy(&val, &raw_val, sizeof(val));
            assert(val == expected.value);

            const auto raw_eq = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
            float equipment = 0;
            std::memcpy(&equipment, &raw_eq, sizeof(equipment));
            assert(equipment == expected.equipment);
        }

        assert(at - delta_start == delta_len);
        assert(at - fields_start == fields_len);
        assert(at == block.bit_pos());
    }

    // An entry with zero values is accepted and decodes with a count of zero.
    {
        const uint64_t component_guid = 0x10000fe;
        const uint32_t array_key = 43;
        const uint32_t item_id = 102;

        StatFloatArrayEntry entry;
        entry.record_id = 0x5429e616d8a4179eULL;

        const auto block = StatFloatArrayCodec::stat_values(component_guid, array_key, item_id, entry);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 0;

        assert(ue5::read_bits(data, len, at, 1) == 0);   // custom delta
        assert(ue5::read_bits(data, len, at, 1) == 0);   // subobject
        assert(ue5::read_bits(data, len, at, 64) == component_guid);
        assert(ue5::read_bits(data, len, at, 32) == 0);  // server_id
        assert(ue5::read_bits(data, len, at, 32) == 0);  // randomizer
        assert(ue5::read_bits(data, len, at, 1) == 1);   // stably named

        const auto fields_len = ue5::read_sip(data, len, at);
        const auto fields_start = at;
        assert(ue5::read_serialize_int(data, len, at, StatFloatArrayCodec::kFieldMax)
               == StatFloatArrayCodec::kOwnerField);

        const auto delta_len = ue5::read_sip(data, len, at);
        const auto delta_start = at;
        assert(ue5::read_bits(data, len, at, 1) == 0);   // legacy fast array path

        assert(ue5::read_bits(data, len, at, 32) == array_key);
        assert(ue5::read_bits(data, len, at, 32) == array_key - 1);
        assert(ue5::read_bits(data, len, at, 32) == 0);  // 0 deleted
        assert(ue5::read_bits(data, len, at, 32) == 1);  // 1 changed
        assert(ue5::read_bits(data, len, at, 32) == item_id);

        assert(ue5::read_bits(data, len, at, 64) == entry.record_id);
        assert(ue5::read_bits(data, len, at, 16) == 0);  // count of values is 0

        assert(at - delta_start == delta_len);
        assert(at - fields_start == fields_len);
        assert(at == block.bit_pos());
    }

    // stat_ended encodes a deletion with the deleted flag set and no item payload.
    {
        const uint64_t component_guid = 0x10000fe;
        const uint32_t array_key = 44;
        const uint32_t item_id = 103;

        const auto block = StatFloatArrayCodec::stat_ended(component_guid, array_key, item_id);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 0;

        assert(ue5::read_bits(data, len, at, 1) == 0);   // custom delta
        assert(ue5::read_bits(data, len, at, 1) == 0);   // subobject
        assert(ue5::read_bits(data, len, at, 64) == component_guid);
        assert(ue5::read_bits(data, len, at, 32) == 0);  // server_id
        assert(ue5::read_bits(data, len, at, 32) == 0);  // randomizer
        assert(ue5::read_bits(data, len, at, 1) == 1);   // stably named

        const auto fields_len = ue5::read_sip(data, len, at);
        const auto fields_start = at;
        assert(ue5::read_serialize_int(data, len, at, StatFloatArrayCodec::kFieldMax)
               == StatFloatArrayCodec::kOwnerField);

        const auto delta_len = ue5::read_sip(data, len, at);
        const auto delta_start = at;
        assert(ue5::read_bits(data, len, at, 1) == 0);   // legacy fast array path

        assert(ue5::read_bits(data, len, at, 32) == array_key);
        assert(ue5::read_bits(data, len, at, 32) == array_key - 1);
        assert(ue5::read_bits(data, len, at, 32) == 1);  // 1 deleted item (deleted flag set)
        assert(ue5::read_bits(data, len, at, 32) == 0);  // 0 changed items
        assert(ue5::read_bits(data, len, at, 32) == item_id);

        // No item payload follows: delta and fields end immediately after item_id.
        assert(at - delta_start == delta_len);
        assert(at - fields_start == fields_len);
        assert(at == block.bit_pos());
    }

    // Mathematical sizing relationships: ended is shorter than empty values, which is shorter than two values.
    {
        StatFloatArrayEntry entry_two;
        entry_two.record_id = 1;
        entry_two.values.resize(2);

        StatFloatArrayEntry entry_zero;
        entry_zero.record_id = 1;

        const auto block_two = StatFloatArrayCodec::stat_values(0x10000fe, 10, 1, entry_two);
        const auto block_zero = StatFloatArrayCodec::stat_values(0x10000fe, 10, 1, entry_zero);
        const auto block_ended = StatFloatArrayCodec::stat_ended(0x10000fe, 10, 1);

        assert(block_two.bit_pos() == 856);
        assert(block_zero.bit_pos() == 408);
        assert(block_ended.bit_pos() == 328);
        assert(block_two.bit_pos() - block_zero.bit_pos() == 2 * 224);
        assert(block_zero.bit_pos() - block_ended.bit_pos() == 80);
    }

    // stat_values refuses invalid inputs and accepts boundary inputs.
    {
        StatFloatArrayEntry valid_entry;
        valid_entry.record_id = 1;

        // component_guid == 0 throws; component_guid == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_values(0, 1, 1, valid_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, valid_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // array_key == 0 throws; array_key == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_values(1, 0, 1, valid_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, valid_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // array_key > 0x7fffffff throws; array_key == 0x7fffffff does not throw
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_values(1, 0x80000000u, 1, valid_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 0x7fffffffu, 1, valid_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // item_id == 0 throws; item_id == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_values(1, 1, 0, valid_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, valid_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // record_id == 0 throws; record_id == 1 succeeds
        {
            StatFloatArrayEntry zero_record_entry;
            zero_record_entry.record_id = 0;

            bool threw = false;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, zero_record_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, valid_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // values.size() > 0xffff (65536) throws; values.size() == 0xffff (65535) does not throw
        {
            StatFloatArrayEntry over_entry;
            over_entry.record_id = 1;
            over_entry.values.resize(0x10000);

            bool threw = false;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, over_entry); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            StatFloatArrayEntry max_entry;
            max_entry.record_id = 1;
            max_entry.values.resize(0xffff);

            bool ok = true;
            try { StatFloatArrayCodec::stat_values(1, 1, 1, max_entry); }
            catch (...) { ok = false; }
            assert(ok);
        }
    }

    // stat_ended refuses invalid inputs and accepts valid inputs.
    {
        // component_guid == 0 throws; component_guid == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_ended(0, 1, 1); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_ended(1, 1, 1); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // array_key == 0 throws; array_key == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_ended(1, 0, 1); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_ended(1, 1, 1); }
            catch (...) { ok = false; }
            assert(ok);
        }

        // item_id == 0 throws; item_id == 1 succeeds
        {
            bool threw = false;
            try { StatFloatArrayCodec::stat_ended(1, 1, 0); }
            catch (const std::invalid_argument&) { threw = true; }
            assert(threw);

            bool ok = true;
            try { StatFloatArrayCodec::stat_ended(1, 1, 1); }
            catch (...) { ok = false; }
            assert(ok);
        }
    }

    // Two calls with identical inputs produce identical bytes; differing item_id changes bytes without changing length.
    {
        const uint64_t guid = 0x10000fe;
        const uint32_t key = 42;
        const uint32_t item1 = 101;
        const uint32_t item2 = 102;

        StatFloatArrayEntry entry;
        entry.record_id = 0x5429e616d8a4179eULL;
        entry.values.push_back({
            {0x12345678, 0x9abcdef0, 0x11223344, 0x55667788},
            50.0f,
            40.0f,
            10.0f,
        });

        const auto val_first = StatFloatArrayCodec::stat_values(guid, key, item1, entry);
        const auto val_second = StatFloatArrayCodec::stat_values(guid, key, item1, entry);
        assert(val_first.bit_pos() == val_second.bit_pos());
        assert(std::memcmp(val_first.data(), val_second.data(), val_first.byte_size()) == 0);

        const auto val_diff = StatFloatArrayCodec::stat_values(guid, key, item2, entry);
        assert(val_diff.bit_pos() == val_first.bit_pos());
        assert(std::memcmp(val_diff.data(), val_first.data(), val_first.byte_size()) != 0);

        const auto end_first = StatFloatArrayCodec::stat_ended(guid, key, item1);
        const auto end_second = StatFloatArrayCodec::stat_ended(guid, key, item1);
        assert(end_first.bit_pos() == end_second.bit_pos());
        assert(std::memcmp(end_first.data(), end_second.data(), end_first.byte_size()) == 0);

        const auto end_diff = StatFloatArrayCodec::stat_ended(guid, key, item2);
        assert(end_diff.bit_pos() == end_first.bit_pos());
        assert(std::memcmp(end_diff.data(), end_first.data(), end_first.byte_size()) != 0);
    }

    std::cout << "test_stat_float_array_codec: ok\n";
    return 0;
}
