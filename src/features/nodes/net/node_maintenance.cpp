#include "features/nodes/net/node_maintenance.h"

#include <fmt/format.h>
#include <spdlog/fmt/chrono.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cstddef>
#include <utility>

namespace aoc::world {

NodeMaintenance::NodeMaintenance(MaintenanceSchedule schedule, Hooks hooks) : schedule_(schedule), hooks_(std::move(hooks)) {}

std::string NodeMaintenance::utc_text(int64_t unix_seconds) {
    return fmt::format("{:%Y-%m-%d %H:%M:%S} UTC", std::chrono::sys_seconds{std::chrono::seconds{unix_seconds}});
}

void NodeMaintenance::tick() {
    const int64_t now = hooks_.now_seconds();
    const auto due = schedule_.latest(now);
    if (!due) return;  // before the anchor nothing is due
    if (!handled_) {
        if (now >= retry_at_) start(now, *due);
        return;
    }
    if (*due > *handled_) {
        if (*due > *handled_ + schedule_.period)
            spdlog::warn("[NodeMaintenance] {} due instant(s) passed while the loop did not tick (a stall or a clock step): only the latest is charged",
                         (*due - *handled_) / schedule_.period - 1);
        handled_ = *due;
        failed_.clear();
        pass(*due, hooks_.nodes(), "due");
        return;
    }
    if (!failed_.empty() && now >= retry_at_) {
        const std::vector<int64_t> again(failed_.begin(), failed_.end());
        failed_.clear();
        pass(failed_due_, again, "retry");
    }
}

// The first tick: the store says which nodes were charged before and for which instant. Only a node with an earlier one is charged now.
void NodeMaintenance::start(int64_t now, int64_t due) {
    try {
        latest_ = hooks_.latest();
    } catch (const std::exception& ex) {
        retry_at_ = now + kRetrySeconds;
        spdlog::warn("[NodeMaintenance] the last charges could not be read ({}): trying again in {} s", ex.what(), kRetrySeconds);
        return;
    }
    handled_ = due;
    std::vector<int64_t> missed;
    for (const auto node : hooks_.nodes())
        if (const auto it = latest_.find(node); it != latest_.end() && it->second.due < due) missed.push_back(node);
    spdlog::info("[NodeMaintenance] every {} s from {}: the next at {}; {} node(s) were last charged before the latest due instant, {}",
                 schedule_.period, utc_text(schedule_.anchor), utc_text(schedule_.next_after(now)), missed.size(), utc_text(due));
    failed_.clear();
    if (!missed.empty()) pass(due, missed, "catch-up");
}

void NodeMaintenance::pass(int64_t due, const std::vector<int64_t>& nodes, const char* why) {
    const auto started = std::chrono::steady_clock::now();
    size_t charged = 0, paid = 0, missed = 0;
    failed_due_ = due;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto before = paid + missed;
        if (settle(nodes[i], due, paid, missed)) {
            if (paid + missed != before) ++charged;
            continue;
        }
        // The store refused: with it down every call costs the connect timeout while the game loop waits (#1128), so the rest wait for the retry.
        failed_.insert(nodes.begin() + static_cast<std::ptrdiff_t>(i), nodes.end());
        break;
    }
    if (!failed_.empty()) retry_at_ = hooks_.now_seconds() + kRetrySeconds;
    // The pass holds the game lock (docs/settlement-building-boons.md "Maintenance"): its duration is logged to see when it hurts.
    spdlog::info("[NodeMaintenance] {} at {}: {} node(s) charged, {} building(s) paid, {} missed{} ({} ms)", why, utc_text(due), charged, paid, missed,
                 failed_.empty() ? std::string() : fmt::format(", {} node(s) refused by the store, tried again in {} s", failed_.size(), kRetrySeconds),
                 std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
}

// One node: false when the store refused (nothing stored), true when it was settled or has nothing to pay.
bool NodeMaintenance::settle(int64_t node, int64_t due, size_t& paid, size_t& missed) {
    const auto bill = hooks_.bill(node);
    if (bill.empty()) return true;
    MaintenanceCharge charge;
    try {
        charge = hooks_.charge(node, due, bill);
    } catch (const std::exception& ex) {
        spdlog::warn("[NodeMaintenance] node {:#x}: the store refused the charge for {}: {}", static_cast<uint64_t>(node), utc_text(due), ex.what());
        return false;
    }
    MaintenanceOutcome outcome{due, 0, 0, 0};
    for (const auto& line : charge.lines) {
        if (line.paid) {
            ++paid;
            outcome.copper_paid += line.copper;
            continue;
        }
        ++missed;
        ++outcome.missed;
        outcome.copper_missed += line.copper;
        const auto name = hooks_.record_name ? hooks_.record_name(line.building) : std::string();
        spdlog::warn("[NodeMaintenance] node {:#x}: {} (plot {:#x}) missed its maintenance at {}: {} copper and its materials were not all there (the treasury holds {})",
                     static_cast<uint64_t>(node), name.empty() ? fmt::format("building {:#x}", line.building) : name, static_cast<uint64_t>(line.plot),
                     utc_text(due), line.copper, charge.treasury);
    }
    latest_[node] = outcome;
    if (hooks_.charged) {
        std::set<int64_t> billed;
        for (const auto& line : bill)
            for (const auto& [item, quantity] : line.items) billed.insert(item);
        hooks_.charged(node, charge, billed);
    }
    return true;
}

std::string NodeMaintenance::note(int64_t node) const {
    if (!handled_) return {};
    auto text = fmt::format("maintenance: every {} week(s), next {}", schedule_.period / kMaintenanceWeekSeconds, utc_text(schedule_.next_after(hooks_.now_seconds())));
    if (const auto it = latest_.find(node); it != latest_.end())
        text += fmt::format("; last {}: {} copper paid, {} building(s) missed ({} copper)", utc_text(it->second.due), it->second.copper_paid,
                            it->second.missed, it->second.copper_missed);
    else
        text += "; not charged yet";
    return text;
}

}  // namespace aoc::world
