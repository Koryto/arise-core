#pragma once
// Runtime state for world relic discovery, the server-wide rally countdown,
// GameState field-32 map markers, and ground caravan-cargo tracking.
//
// Wire facts vs server policy (docs/node-relic-wire.md):
//   - Client toast RPCs 276 (ClientShowRelicPickedUpByCaravanToast) and 277
//     (ClientShowRelicSpawnToast) are proven CL439850 controller RPCs.
//   - GameState field 32 (ReplicatedGlobalQuestCache) item wire format is
//     proven (global_quest_codec.h); using zLegacy_EVT_Test_Relic
//     (0x5429e8cf35713ddf) to draw a world-map circle for an uncollected relic
//     is server policy (no retail relic spawn protocol observations exists).
//   - The 30-minute rally timer (1800s default in config/nodes.json) and
//     60-minute ground lifetime (3600s default) are server policy.

#include "features/dynamic_events/wire/global_quest_codec.h"
#include "features/nodes/data/node_settings.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct PendingRelicSpawn {
    uint64_t id = 0;
    uint64_t relic_id = 0;
    uint64_t item_id = 0;
    uint32_t quality = 1;
    std::string relic_name;
    std::string display_name;
    double x_cm = 0.0;
    double y_cm = 0.0;
    double z_cm = 0.0;
    double yaw_deg = 0.0;
    uint64_t zoi_id = 0;
    uint64_t poi_id = 0;
    std::string zone_label;
    std::string source_label;
    std::array<uint32_t, 4> marker_guid{};
    double start_sync_seconds = 0.0;
    std::chrono::steady_clock::time_point discovered_at{};
    std::chrono::steady_clock::time_point spawns_at{};
};

struct GroundRelicCrate {
    uint64_t crate_serial = 0;
    uint64_t relic_id = 0;
    uint64_t item_id = 0;
    std::string relic_name;
    std::string display_name;
    double x_cm = 0.0;
    double y_cm = 0.0;
    double z_cm = 0.0;
    uint64_t zoi_id = 0;
    uint64_t poi_id = 0;
    std::string zone_label;
    std::array<uint32_t, 4> marker_guid{};
    double start_sync_seconds = 0.0;
    std::chrono::steady_clock::time_point spawned_at{};
    std::chrono::steady_clock::time_point expires_at{};
};

class RelicWorldSpawns {
public:
    using Clock = std::chrono::steady_clock;

    // CacheDB FQuestRecord zLegacy_EVT_Test_Relic (design/world-events.json).
    static constexpr uint64_t kMapMarkerQuestRecord = 0x5429e8cf35713ddfULL;
    // Matches EventQuestWire::marker_centre (global_quest_codec.h:18).
    static constexpr double kMapMarkerLiftCm = 4000.0;

    // Formats a relic's display name as a player-facing event label ("Relic: <Name>").
    static std::string event_title(std::string_view display_name);

    void configure(const world::RelicSpawnRules& rules) { rules_ = rules; }
    const world::RelicSpawnRules& rules() const { return rules_; }

    const PendingRelicSpawn& start_rally(PendingRelicSpawn spawn, Clock::time_point now);
    std::vector<PendingRelicSpawn> take_due(Clock::time_point now);
    size_t rush_all(Clock::time_point now);

    void note_ground_crate(GroundRelicCrate crate);
    std::optional<GroundRelicCrate> take_ground_by_serial(uint64_t crate_serial);
    bool is_relic_ground_crate(uint64_t crate_serial) const { return ground_.contains(crate_serial); }

    // Counts relics currently waiting out their rally timer (before a DroppedCrate
    // exists). Ground crates are already counted by DroppedCrates in
    // GameServer::runtime_relic_item_count, so counting only pending_ avoids
    // double-counting when a rally spawns onto the ground.
    uint64_t pending_item_count(uint64_t item_id) const;

    bool has_map_markers() const { return rules_.map_marker && (!pending_.empty() || !ground_.empty()); }
    std::vector<dynamic_events::GlobalQuestItem> global_quest_items() const;

    const std::vector<PendingRelicSpawn>& pending() const { return pending_; }
    const std::map<uint64_t, GroundRelicCrate>& ground() const { return ground_; }
    void clear();

private:
    std::array<uint32_t, 4> next_marker_guid(uint64_t relic_id);
    dynamic_events::GlobalQuestItem build_marker_item(const std::array<uint32_t, 4>& instance,
                                                      double x_cm, double y_cm, double z_cm,
                                                      uint64_t zoi_id, double start_sync_seconds) const;

    world::RelicSpawnRules rules_{};
    uint64_t next_id_ = 1;
    uint64_t next_marker_seq_ = 1;
    std::vector<PendingRelicSpawn> pending_;
    std::map<uint64_t, GroundRelicCrate> ground_;
};

}  // namespace aoc::net
