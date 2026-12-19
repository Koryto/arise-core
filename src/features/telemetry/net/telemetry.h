#pragma once
// Optional seam for game telemetry.
// Standalone core builds link no_telemetry.cpp (all families stay off; every record call is a no-op).
// When modules/anticheat is present, it links the real telemetry writer, buffer, and PostgreSQL store.

#include "features/telemetry/data/telemetry_event.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace aoc::storage::pg {
class Database;
}

namespace aoc::telemetry {

struct TelemetrySettings {
    std::array<bool, kFamilyCount> enabled{};
    std::chrono::seconds position_interval{5};
    std::chrono::seconds flush_interval{10};
    size_t batch_rows = 5000;
    size_t queue_rows = 50000;
    std::string tablespace;
    std::map<std::string, uint32_t> retention_days{
        {"kills", 365}, {"deaths", 365}, {"pvp_kills", 365}, {"xp", 365}, {"progress", 365},
        {"suspects", 365}, {"ability_uses", 90}, {"harvests", 90}, {"positions", 90}, {"presence", 365}};

    static TelemetrySettings from_dev_settings();
};

class Telemetry {
public:
    struct Stats {
        std::array<uint64_t, kFamilyCount> written{};
        std::array<uint64_t, kFamilyCount> refused{};
        std::array<uint64_t, kFamilyCount> dropped{};
        uint64_t thinned = 0;
        uint64_t unreadable = 0;
        uint64_t suspects_capped = 0;
        uint64_t flushes = 0;
        uint64_t partitions_made = 0, partitions_dropped = 0, rows_trimmed = 0;
    };

    static constexpr uint32_t kSuspectRowsPerWindow = 20;
    static constexpr std::chrono::seconds kSuspectWindow{10};

    Telemetry(storage::pg::Database& probe, TelemetrySettings settings);
    ~Telemetry();
    Telemetry(const Telemetry&) = delete;
    Telemetry& operator=(const Telemetry&) = delete;

    void bind();
    bool on(Family family) const { return on_[static_cast<size_t>(family)].load(std::memory_order_relaxed); }
    void record(const Event& event);
    void suspect(std::string_view kind, std::string_view who, std::string_view detail, std::string_view account, bool summary);
    void xp(std::string_view character, XpSource source, std::string_view ref, uint64_t leveling_type, int64_t requested, int64_t paid, uint64_t ref_id = 0);
    void progress(std::string_view character, Milestone kind, std::string_view ref, int64_t a = 0, int64_t b = 0, int64_t c = 0, uint64_t ref_id = 0);
    void kill(std::string_view character, uint64_t killed, uint64_t node, bool counted, std::string_view creature_class, int64_t level, int64_t elite, int64_t xp, bool loot,
              float x, float y, float z);
    void death(std::string_view character, DeathCause cause, std::string_view killer, float x, float y, float z);
    void pvp_kill(std::string_view killer, std::string_view victim, int64_t victim_tier, int64_t killer_level, int64_t victim_level, float corruption_before,
                  float corruption_after);
    void ability_use(std::string_view character, uint64_t ability, int64_t client_instance, uint64_t target, uint64_t target_kind, int64_t result);
    void harvest(std::string_view character, std::string_view what, HarvestStage stage, std::chrono::steady_clock::time_point began, uint64_t ref_id = 0,
                 const std::array<double, 3>* at = nullptr);
    bool position_due(std::chrono::steady_clock::time_point now);
    void position(std::string_view character, float x, float y, float z, int64_t mode, Carrier carrier, uint64_t node);
    void presence(std::string_view character, std::string_view account, bool entered);
    void stop();
    size_t pending() const;
    Stats stats() const;

private:
    struct Impl;
    std::array<std::atomic<bool>, kFamilyCount> on_{};
    std::unique_ptr<Impl> impl_;
};

}  // namespace aoc::telemetry
