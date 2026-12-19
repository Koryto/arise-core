// Holds the bodies moved out of stat_int32_delta.h.
// The header's own file comment explains the thing.
#include "protocol/wire/stat_int32_delta.h"

#include <cstring>
#include <stdexcept>

namespace aoc::wire {

std::array<uint8_t, 32> initial_stat_int32_without_base(
    uint64_t record, int32_t value) {
    std::array<uint8_t, 32> out{};
    auto put = [&](unsigned offset, uint64_t v, unsigned size) {
        for (unsigned i = 0; i < size; ++i) out[offset + i] = uint8_t(v >> (8 * i));
    };
    put(0, 1, 4);           // ArrayReplicationKey
    put(4, 0xffffffff, 4);  // BaseReplicationKey: initial state
    put(8, 0, 4);           // NumDeleted
    put(12, 1, 4);          // NumChanged
    put(16, 1, 4);          // Item ReplicationID
    put(20, record, 8);
    put(28, uint32_t(value), 4);
    return out;
}

std::vector<uint8_t> stat_array_delta(uint32_t array_key, int32_t base_key, const std::vector<StatArrayItem>& items) {
    if (!array_key || array_key > 0x7fffffff) throw std::invalid_argument("FastArray key must be a positive int32");
    if (items.empty()) throw std::invalid_argument("A stat delta needs at least one item");
    // 16 bytes per plain item, 24 per flagged one: the size is the sum of the items'.
    size_t size = 16;
    for (const auto& item : items) size += item.buckets ? 24 : 16;
    std::vector<uint8_t> out(size);
    auto put = [&](size_t offset, uint64_t v, unsigned size_bytes) {
        for (unsigned i = 0; i < size_bytes; ++i) out[offset + i] = uint8_t(v >> (8 * i));
    };
    const auto float_bits = [](float f) {
        int32_t bits;
        std::memcpy(&bits, &f, sizeof bits);
        return static_cast<uint32_t>(bits);
    };
    put(0, array_key, 4);
    put(4, static_cast<uint32_t>(base_key), 4);
    put(8, 0, 4);
    put(12, static_cast<uint32_t>(items.size()), 4);
    size_t at = 16;
    for (const auto& item : items) {
        put(at, item.replication_id, 4);
        put(at + 4, item.record, 8);
        put(at + 12, float_bits(item.value), 4);
        at += 16;
        if (item.buckets) {
            // FStatInt32InstRep: Value 0x18, base 0x1C, EquipmentValue 0x20
            // (client type layout), as in
            // retail's flagged items (fixtures/reference trace bits 666382..667662).
            put(at, float_bits(item.base), 4);
            put(at + 4, float_bits(item.equipment), 4);
            at += 8;
        }
    }
    return out;
}

}  // namespace aoc::wire
