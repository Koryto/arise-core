#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::wire {
// CL439850, FStatInt32Rep legacy FastArray path (protocol-ref).
// One initial item; only records whose definition +0x247 is false are valid.
// FStatInt32InstRep::NetSerialize (protocol-ref) uses raw u64 + raw i32,
// not SerializeIntPacked. Base/equipment values are absent for these records.
std::array<uint8_t, 32> initial_stat_int32_without_base(
    uint64_t record, int32_t value);
// Packed int32 transport also carries IEEE754 float values (EStatRecordType=0).
// Each input record must have bReplicateBaseAndEquipment (+0x247) false.
template <size_t N>
inline std::array<uint8_t, 16 + 16 * N> initial_float_stats_without_base(
    const std::array<std::pair<uint64_t, float>, N>& stats) {
    static_assert(N > 0 && N < 256);
    std::array<uint8_t, 16 + 16 * N> out{};
    out[0] = 1;
    for (size_t i = 4; i < 8; ++i) out[i] = 0xff;
    out[12] = static_cast<uint8_t>(N);
    for (size_t i = 0; i < N; ++i) {
        int32_t bits;
        static_assert(sizeof(bits) == sizeof(stats[i].second));
        std::memcpy(&bits, &stats[i].second, sizeof(bits));
        const auto item = initial_stat_int32_without_base(stats[i].first, bits);
        for (size_t j = 0; j < 16; ++j) out[16 + i * 16 + j] = item[16 + j];
        out[16 + i * 16] = static_cast<uint8_t>(i + 1);
    }
    return out;
}
// One item of the stat FastArray: a stable ReplicationID per stat slot, the
// stat record and the float value carried as int32 bits. A stat whose
// definition sets bReplicatesBaseAndEquipmentBuckets (design/stat-definitions.json
// `replicates_base_and_equipment_buckets`) also carries its base and equipment
// buckets: `buckets` writes the 24-byte item [ReplicationID u32][record u64]
// [Value f32][Base f32][EquipmentValue f32], the order of the SDK's
// FStatInt32InstRep (client type layout Value 0x18,
// base 0x1C, EquipmentValue 0x20). Retail's own array mixes both sizes: the run at
// fixtures/reference trace bits 666382..667662 holds rids 387, 668, 390 and 669 as
// 24-byte items between 16-byte ones (docs/stat-system.md, "Flagged stats").
struct StatArrayItem {
    uint32_t replication_id = 0;
    uint64_t record = 0;
    float value = 0;
    bool buckets = false;
    float base = 0;
    float equipment = 0;
    bool operator==(const StatArrayItem&) const = default;
};
// Legacy FastArray delta with complete items: [ArrayReplicationKey]
// [BaseReplicationKey][NumDeleted 0][NumChanged N], then per item
// [ReplicationID u32][record u64][float bits i32], plus [base f32][equipment f32]
// for an item with `buckets` (16 or 24 bytes, so the size is the sum of the
// items', not 16 per item). A base key of -1 resets the
// client's array to these items; any other base key must be the key the client
// holds, and the items replace or extend what it has.
std::vector<uint8_t> stat_array_delta(uint32_t array_key, int32_t base_key, const std::vector<StatArrayItem>& items);
} // namespace aoc::wire
