#pragma once
// Optional seam for the item/drop audit log.
// Standalone core builds link no_drop_log.cpp (running() stays false; every record call is a no-op).
// When modules/management is present, it links the real drop queue, expected-rate simulator, and PostgreSQL store.

#include "features/drop_log/data/drop_event.h"
#include "items/creature_loot.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace aoc::items {
class ItemDefinitionCatalog;
struct ItemInstance;
}
namespace aoc::storage::pg {
class Database;
}

namespace aoc::drop_log {

struct ExpectedRoll {
    const items::CreatureLootCatalog* catalog = nullptr;
    const items::ItemDefinitionCatalog* definitions = nullptr;
    const stats::StatDesignData* stats = nullptr;
    std::string class_path;
    std::vector<uint64_t> tables;
    std::vector<const items::ZoneLoot*> zones;
    items::CreatureLootSubject subject;
    int32_t looter_level = 1;
};

struct DropLogSettings {
    bool enabled = true;
    std::chrono::seconds flush_interval{10};
    size_t batch_rows = 1000;
    size_t queue_rows = 50000;
    uint32_t retention_days = 30;
    uint32_t expected_samples = 1000;

    static DropLogSettings from_dev_settings();
};

class DropLog {
public:
    struct Stats {
        uint64_t written = 0;
        uint64_t flushes = 0;
        uint64_t refused = 0;
        uint64_t dropped = 0;
        uint64_t purged = 0;
    };

    DropLog(storage::pg::Database& probe, DropLogSettings settings);
    ~DropLog();
    DropLog(const DropLog&) = delete;
    DropLog& operator=(const DropLog&) = delete;

    void bind(const items::ItemDefinitionCatalog& definitions);
    void record(Kind kind, std::string_view character, std::string source_id, std::string source_name, std::vector<DropItem> items,
                int64_t zone = 0);
    void creature(std::string_view character, std::string source_name, std::vector<DropItem> items, ExpectedRoll expected);
    void station_made(std::string_view mode, std::string_view character, uint64_t recipe,
                      const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& stacks);
    void deconstructed(std::string_view character, uint64_t target, const std::vector<items::ItemInstance>& rewards);
    void stop();

    bool running() const { return active_.load(std::memory_order_relaxed); }
    size_t pending() const;
    Stats stats() const;

private:
    struct Impl;
    std::atomic<bool> active_{false};
    std::unique_ptr<Impl> impl_;
};

}  // namespace aoc::drop_log
