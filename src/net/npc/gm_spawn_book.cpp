// ============================================================================
//  net/npc/gm_spawn_book.cpp -- see gm_spawn_book.h.
// ============================================================================
#include "net/npc/gm_spawn_book.h"

#include <algorithm>

namespace aoc::net {

void GmSpawnBook::queue(const std::string& client_key, const sockaddr_in& addr,
                        const aoc::world::NpcPlacement& placement, NpcSpawnMode mode) {
    std::lock_guard<std::mutex> lk(mu_);
    placements_[placement.id] = placement;
    queue_.push_back(GmSpawnRequest{client_key, addr, placement, mode});
}

std::vector<GmSpawnRequest> GmSpawnBook::take_batch() {
    std::vector<GmSpawnRequest> taken;
    std::lock_guard<std::mutex> lk(mu_);
    taken.swap(queue_);
    return taken;
}

void GmSpawnBook::stand(const std::string& owner, const aoc::world::NpcPlacement& placement) {
    std::lock_guard<std::mutex> lk(mu_);
    placements_[placement.id] = placement;
    owners_[placement.id] = owner;
}

std::vector<std::string> GmSpawnBook::owned_by(const std::string& owner) const {
    std::vector<std::string> ids;
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, who] : owners_)
        if (who == owner) ids.push_back(id);
    return ids;
}

bool GmSpawnBook::stands(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    return placements_.count(id) != 0;
}

std::optional<aoc::world::NpcPlacement> GmSpawnBook::placement(const std::string& id) const {
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = placements_.find(id);
    if (it == placements_.end()) return std::nullopt;
    return it->second;
}

void GmSpawnBook::forget_placement(const std::string& id) {
    std::lock_guard<std::mutex> lk(mu_);
    placements_.erase(id);
    owners_.erase(id);
}

GmSpawnRemoval GmSpawnBook::despawn(const std::string& id) {
    std::lock_guard<std::mutex> lk(mu_);
    GmSpawnRemoval removal;
    if (const auto it = placements_.find(id); it != placements_.end()) {
        removal.found = true;
        removal.archetype = it->second.archetype;
        placements_.erase(it);
    }
    owners_.erase(id);
    const auto before = queue_.size();
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                [&](const GmSpawnRequest& request) { return request.placement.id == id; }),
                queue_.end());
    if (queue_.size() != before) removal.found = true;
    return removal;
}

void GmSpawnBook::forget_connection(const std::string& client_key) {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& request : take_connection(queue_, client_key))
        placements_.erase(request.placement.id);
}

} // namespace aoc::net
