#include "features/nodes/data/node_relic_state.h"

#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace aoc::world {

void validate_node_relic_snapshot(const NodeRelicSnapshot& snapshot) {
    constexpr uint64_t exhausted = uint64_t{1} << 32;
    if (!snapshot.next_guid_seq || snapshot.next_guid_seq > exhausted ||
        snapshot.revision > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        throw std::invalid_argument("Invalid relic revision or GUID allocator");
    std::set<std::array<uint32_t, 4>> guids;
    for (const auto& [node, state] : snapshot.nodes) {
        if (!node || state.bonus_slots < 0) throw std::invalid_argument("Invalid relic node state");
        std::set<uint8_t> occupied;
        for (const auto& relic : state.relic_instances) {
            const std::array<uint32_t, 4> guid{
                relic.relic_guid_a, relic.relic_guid_b, relic.relic_guid_c, relic.relic_guid_d};
            if (relic.node_id != node || !relic.relic_record_id ||
                guid == std::array<uint32_t, 4>{} || !guids.insert(guid).second ||
                relic.relic_guid_d >= snapshot.next_guid_seq ||
                (relic.is_relic_active && (relic.slot_occupied == 255 || !occupied.insert(relic.slot_occupied).second)) ||
                !std::isfinite(relic.relic_expiration_in_sync_time) ||
                !std::isfinite(relic.spawn_location_x) || !std::isfinite(relic.spawn_location_y) ||
                !std::isfinite(relic.spawn_location_z) || !std::isfinite(relic.spawn_rotation_pitch) ||
                !std::isfinite(relic.spawn_rotation_yaw) || !std::isfinite(relic.spawn_rotation_roll))
                throw std::invalid_argument("Invalid or duplicate stored relic instance");
        }
    }
}

}  // namespace aoc::world
