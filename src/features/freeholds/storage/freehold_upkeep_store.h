#pragma once
// Storage layer for weekly freehold upkeep (migration 220: node.freehold_upkeep_*).
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::freeholds {

struct FreeholdUpkeepEntry {
    int64_t estate = 0;
    std::string owner_character;
    std::string owner_name;
    int64_t due_epoch = 0;
    std::optional<int64_t> grace_epoch;
    std::optional<int64_t> last_paid_epoch;
    int32_t chest_items = 0;
    bool operator==(const FreeholdUpkeepEntry&) const = default;
};

enum class FreeholdChargeOutcome {
    Gone,
    NotDue,
    Paid,
    OverdueStarted,
    OverdueWaiting,
    EvictDue,
};

struct FreeholdChargeResult {
    FreeholdChargeOutcome outcome = FreeholdChargeOutcome::Gone;
    int64_t balance = 0;
    std::optional<int64_t> due_epoch;
    std::optional<int64_t> grace_epoch;
    bool operator==(const FreeholdChargeResult&) const = default;
};

struct FreeholdEvictResult {
    bool evicted = false;
    int32_t items_returned = 0;
    int32_t mails_sent = 0;
    bool operator==(const FreeholdEvictResult&) const = default;
};

class IFreeholdUpkeepRepository {
public:
    virtual ~IFreeholdUpkeepRepository() = default;

    virtual std::vector<FreeholdUpkeepEntry> list() = 0;
    virtual FreeholdChargeResult charge(int64_t estate, const std::string& owner, uint64_t currency, int64_t copper,
                                        int32_t period_seconds, int32_t grace_seconds) = 0;
    virtual FreeholdEvictResult evict(int64_t estate, const std::string& owner, const std::string& estate_name,
                                      int64_t now_ms, int64_t expires_ms) = 0;
    virtual bool set_due(int64_t estate, int64_t due_epoch, std::optional<int64_t> grace_epoch) = 0;
};

}  // namespace aoc::freeholds

namespace aoc::storage::pg {

class FreeholdUpkeepStore final : public aoc::freeholds::IFreeholdUpkeepRepository {
public:
    explicit FreeholdUpkeepStore(Database& database) : database_(database) {}

    std::vector<aoc::freeholds::FreeholdUpkeepEntry> list() override;
    aoc::freeholds::FreeholdChargeResult charge(int64_t estate, const std::string& owner, uint64_t currency, int64_t copper,
                                                int32_t period_seconds, int32_t grace_seconds) override;
    aoc::freeholds::FreeholdEvictResult evict(int64_t estate, const std::string& owner, const std::string& estate_name,
                                              int64_t now_ms, int64_t expires_ms) override;
    bool set_due(int64_t estate, int64_t due_epoch, std::optional<int64_t> grace_epoch) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
