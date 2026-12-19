#include "features/drop_log/net/drop_log.h"

namespace aoc::drop_log {

struct DropLog::Impl {};

DropLogSettings DropLogSettings::from_dev_settings() {
    DropLogSettings out;
    out.enabled = false;
    return out;
}

DropLog::DropLog(storage::pg::Database& /*probe*/, DropLogSettings /*settings*/) {}
DropLog::~DropLog() = default;

void DropLog::bind(const items::ItemDefinitionCatalog& /*definitions*/) {}
void DropLog::record(Kind /*kind*/, std::string_view /*character*/, std::string /*source_id*/, std::string /*source_name*/, std::vector<DropItem> /*items*/, int64_t /*zone*/) {}
void DropLog::creature(std::string_view /*character*/, std::string /*source_name*/, std::vector<DropItem> /*items*/, ExpectedRoll /*expected*/) {}
void DropLog::station_made(std::string_view /*mode*/, std::string_view /*character*/, uint64_t /*recipe*/, const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& /*stacks*/) {}
void DropLog::deconstructed(std::string_view /*character*/, uint64_t /*target*/, const std::vector<items::ItemInstance>& /*rewards*/) {}
void DropLog::stop() {}
size_t DropLog::pending() const { return 0; }
DropLog::Stats DropLog::stats() const { return {}; }

}  // namespace aoc::drop_log
