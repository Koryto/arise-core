#include "world/quest_spawn_actors.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>

namespace aoc::world {

std::optional<uint64_t> QuestSpawnActors::find(const std::string& owner, uint64_t spawn, uint32_t index) const {
    const auto found = actors_.find(std::make_tuple(owner, spawn, index));
    if (found == actors_.end()) return std::nullopt;
    return found->second;
}

void QuestSpawnActors::bind(const std::string& owner, uint64_t spawn, uint32_t index, uint64_t actor) {
    unbind(owner, spawn, index);
    actors_[std::make_tuple(owner, spawn, index)] = actor;
    if (!owner.empty()) owner_of_actor_[actor] = owner;
}

std::optional<uint64_t> QuestSpawnActors::unbind(const std::string& owner, uint64_t spawn, uint32_t index) {
    const auto found = actors_.find(std::make_tuple(owner, spawn, index));
    if (found == actors_.end()) return std::nullopt;
    const auto actor = found->second;
    actors_.erase(found);
    owner_of_actor_.erase(actor);
    return actor;
}

const std::string* QuestSpawnActors::owner_of(uint64_t actor) const {
    const auto found = owner_of_actor_.find(actor);
    return found == owner_of_actor_.end() ? nullptr : &found->second;
}

bool QuestSpawnActors::visible_to(const std::string& character, uint64_t actor) const {
    if (owner_of_actor_.empty()) return true;
    const auto found = owner_of_actor_.find(actor);
    return found == owner_of_actor_.end() || found->second == character;
}

bool QuestSpawnActors::same_owner(uint64_t a, uint64_t b) const {
    if (owner_of_actor_.empty()) return true;
    const auto* owner_a = owner_of(a);
    const auto* owner_b = owner_of(b);
    if (!owner_a || !owner_b) return !owner_a && !owner_b;
    return *owner_a == *owner_b;
}

}  // namespace aoc::world
