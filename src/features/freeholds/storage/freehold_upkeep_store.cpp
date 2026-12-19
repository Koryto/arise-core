#include "features/freeholds/storage/freehold_upkeep_store.h"

#include <climits>
#include <stdexcept>
#include <utility>

namespace aoc::storage::pg {

namespace {

using aoc::freeholds::FreeholdChargeOutcome;
using aoc::freeholds::FreeholdChargeResult;
using aoc::freeholds::FreeholdEvictResult;
using aoc::freeholds::FreeholdUpkeepEntry;

std::string estate_text(int64_t estate) {
    if (estate <= 0) throw std::invalid_argument("A freehold estate id must be > 0");
    return std::to_string(static_cast<uint64_t>(estate));
}

FreeholdChargeOutcome parse_outcome(const std::string& text) {
    if (text == "paid") return FreeholdChargeOutcome::Paid;
    if (text == "overdue_started") return FreeholdChargeOutcome::OverdueStarted;
    if (text == "overdue_waiting") return FreeholdChargeOutcome::OverdueWaiting;
    if (text == "evict_due") return FreeholdChargeOutcome::EvictDue;
    if (text == "not_due") return FreeholdChargeOutcome::NotDue;
    return FreeholdChargeOutcome::Gone;
}

}  // namespace

std::vector<FreeholdUpkeepEntry> FreeholdUpkeepStore::list() {
    auto session = database_.session();
    const auto rows = session.exec("select out_estate, out_owner_character, out_owner_name, out_due_epoch,"
                                   " out_grace_epoch, out_last_paid_epoch, out_chest_items"
                                   " from node.freehold_upkeep_list()");
    std::vector<FreeholdUpkeepEntry> out;
    out.reserve(static_cast<size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) {
        FreeholdUpkeepEntry entry;
        entry.estate = static_cast<int64_t>(rows.identifier(row, 0));
        entry.owner_character = rows.text(row, 1);
        entry.owner_name = rows.text(row, 2);
        entry.due_epoch = rows.integer(row, 3);
        if (!rows.null(row, 4)) entry.grace_epoch = rows.integer(row, 4);
        if (!rows.null(row, 5)) entry.last_paid_epoch = rows.integer(row, 5);
        entry.chest_items = static_cast<int32_t>(rows.integer(row, 6));
        out.push_back(std::move(entry));
    }
    return out;
}

FreeholdChargeResult FreeholdUpkeepStore::charge(int64_t estate, const std::string& owner, uint64_t currency, int64_t copper,
                                                 int32_t period_seconds, int32_t grace_seconds) {
    if (currency == 0 || currency > static_cast<uint64_t>(INT64_MAX))
        throw std::invalid_argument("FreeholdUpkeepStore::charge requires a valid CurrencyDef");
    auto session = database_.session();
    const auto rows = session.exec(
        "select out_outcome, out_balance, out_due_epoch, out_grace_epoch"
        " from node.freehold_upkeep_charge($1::numeric, $2::text, $3::bigint, $4::bigint, $5::integer, $6::integer)",
        {estate_text(estate), owner, std::to_string(currency), std::to_string(copper),
         std::to_string(period_seconds), std::to_string(grace_seconds)});
    FreeholdChargeResult res;
    if (rows.empty()) return res;
    res.outcome = parse_outcome(rows.text(0, 0));
    res.balance = rows.integer(0, 1);
    if (!rows.null(0, 2)) res.due_epoch = rows.integer(0, 2);
    if (!rows.null(0, 3)) res.grace_epoch = rows.integer(0, 3);
    return res;
}

FreeholdEvictResult FreeholdUpkeepStore::evict(int64_t estate, const std::string& owner, const std::string& estate_name,
                                               int64_t now_ms, int64_t expires_ms) {
    auto session = database_.session();
    const auto rows = session.exec(
        "select out_evicted, out_items_returned, out_mails_sent"
        " from node.freehold_upkeep_evict($1::numeric, $2::text, $3::text, $4::bigint, $5::bigint)",
        {estate_text(estate), owner, estate_name, std::to_string(now_ms), std::to_string(expires_ms)});
    FreeholdEvictResult res;
    if (rows.empty()) return res;
    res.evicted = rows.boolean(0, 0);
    res.items_returned = static_cast<int32_t>(rows.integer(0, 1));
    res.mails_sent = static_cast<int32_t>(rows.integer(0, 2));
    return res;
}

bool FreeholdUpkeepStore::set_due(int64_t estate, int64_t due_epoch, std::optional<int64_t> grace_epoch) {
    auto session = database_.session();
    const std::optional<std::string> grace = grace_epoch ? std::optional<std::string>(std::to_string(*grace_epoch)) : std::nullopt;
    return session.exec("select node.freehold_upkeep_set_due($1::numeric, $2::bigint, $3::bigint)",
                        {estate_text(estate), std::to_string(due_epoch), grace})
        .boolean(0, 0);
}

}  // namespace aoc::storage::pg
