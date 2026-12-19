#include "world/population_event_holds.h"

#include <cmath>

namespace aoc::world {

void PopulationEventHolds::add_slot(const std::string& slot, uint64_t spawn_record, double x_cm, double y_cm) {
    if (slot.empty() || !spawn_record) return;
    by_record_[spawn_record].push_back({slot, x_cm, y_cm});
}

std::optional<std::string> PopulationEventHolds::hold(uint64_t run, const std::string& holder, uint64_t spawn_record,
                                                      double x_cm, double y_cm) {
    if (by_holder_.count(holder)) return std::nullopt;  // its slot's earlier creature took it already
    const auto points = by_record_.find(spawn_record);
    if (points == by_record_.end()) return std::nullopt;
    for (const auto& p : points->second) {
        if (std::hypot(p.x_cm - x_cm, p.y_cm - y_cm) > kSamePointCm) continue;
        by_holder_.emplace(holder, Holding{run, p.slot});
        auto& holders = holders_[p.slot];
        holders.insert(holder);
        if (holders.size() > 1) return std::nullopt;
        return p.slot;
    }
    return std::nullopt;
}

std::optional<std::string> PopulationEventHolds::release_holder(const std::string& holder) {
    const auto it = by_holder_.find(holder);
    if (it == by_holder_.end()) return std::nullopt;
    const auto slot = it->second.slot;
    by_holder_.erase(it);
    const auto holders = holders_.find(slot);
    if (holders == holders_.end()) return std::nullopt;
    holders->second.erase(holder);
    if (!holders->second.empty()) return std::nullopt;
    holders_.erase(holders);
    return slot;
}

std::vector<std::string> PopulationEventHolds::release(uint64_t run) {
    std::vector<std::string> freed;
    for (const auto& holder : holder_keys())
        if (by_holder_.at(holder).run == run)
            if (auto slot = release_holder(holder)) freed.push_back(std::move(*slot));
    return freed;
}

std::vector<std::string> PopulationEventHolds::holder_keys() const {
    std::vector<std::string> out;
    out.reserve(by_holder_.size());
    for (const auto& [holder, holding] : by_holder_) out.push_back(holder);
    return out;
}

}  // namespace aoc::world
