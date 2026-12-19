#include "world/hate_reverse_index.h"

#include <algorithm>

namespace aoc::world {

void HateReverseIndex::add(uint64_t actor, const std::string& key) {
    if (key.empty()) return;
    auto& actors = actors_by_target_[key];
    if (!actors.insert(actor).second) return;
    targets_by_actor_[actor].push_back(key);
}

void HateReverseIndex::remove(uint64_t actor, const std::string& key) {
    if (key.empty()) return;
    const auto t_it = actors_by_target_.find(key);
    if (t_it == actors_by_target_.end()) return;
    if (t_it->second.erase(actor) == 0) return;
    if (t_it->second.empty()) actors_by_target_.erase(t_it);

    if (const auto a_it = targets_by_actor_.find(actor); a_it != targets_by_actor_.end()) {
        auto& keys = a_it->second;
        if (const auto pos = std::find(keys.begin(), keys.end(), key); pos != keys.end()) {
            *pos = std::move(keys.back());
            keys.pop_back();
        }
        if (keys.empty()) targets_by_actor_.erase(a_it);
    }
}

void HateReverseIndex::remove_actor(uint64_t actor) {
    const auto a_it = targets_by_actor_.find(actor);
    if (a_it == targets_by_actor_.end()) return;
    for (const auto& key : a_it->second) {
        const auto t_it = actors_by_target_.find(key);
        if (t_it == actors_by_target_.end()) continue;
        t_it->second.erase(actor);
        if (t_it->second.empty()) actors_by_target_.erase(t_it);
    }
    targets_by_actor_.erase(a_it);
}

void HateReverseIndex::remove_target(const std::string& key) {
    const auto t_it = actors_by_target_.find(key);
    if (t_it == actors_by_target_.end()) return;
    for (const uint64_t actor : t_it->second) {
        const auto a_it = targets_by_actor_.find(actor);
        if (a_it == targets_by_actor_.end()) continue;
        auto& keys = a_it->second;
        if (const auto pos = std::find(keys.begin(), keys.end(), key); pos != keys.end()) {
            *pos = std::move(keys.back());
            keys.pop_back();
        }
        if (keys.empty()) targets_by_actor_.erase(a_it);
    }
    actors_by_target_.erase(t_it);
}

void HateReverseIndex::clear() {
    actors_by_target_.clear();
    targets_by_actor_.clear();
}

bool HateReverseIndex::hated_by_any(const std::string& key) const noexcept {
    if (key.empty()) return false;
    return actors_by_target_.find(key) != actors_by_target_.end();
}

std::vector<uint64_t> HateReverseIndex::actors_hating(const std::string& key) const {
    const auto t_it = actors_by_target_.find(key);
    if (t_it == actors_by_target_.end()) return {};
    return {t_it->second.begin(), t_it->second.end()};
}

}  // namespace aoc::world
