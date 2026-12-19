#include "items/transient_inventory_repository.h"
#include <stdexcept>

namespace aoc::items {

void TransientInventoryRepository::hold(const std::string& owner) {
    check_write(owner);
    std::lock_guard lock(mutex_);
    held_.insert_or_assign(owner, Held{});
}

void TransientInventoryRepository::release(const std::string& owner) {
    std::lock_guard lock(mutex_);
    if (write_blocked_ && write_blocked_(owner)) {
        if (const auto at = held_.find(owner); at != held_.end()) at->second.releasing = true;
        return;
    }
    held_.erase(owner);
}

void TransientInventoryRepository::finish_releases() {
    std::lock_guard lock(mutex_);
    for (auto at = held_.begin(); at != held_.end();) {
        if (at->second.releasing && (!write_blocked_ || !write_blocked_(at->first))) at = held_.erase(at);
        else ++at;
    }
}

bool TransientInventoryRepository::holds(const std::string& owner) const {
    std::lock_guard lock(mutex_);
    return held_.count(owner) != 0;
}

std::optional<InventorySnapshot> TransientInventoryRepository::load(const std::string& owner) const {
    {
        std::lock_guard lock(mutex_);
        const auto at = held_.find(owner);
        if (at != held_.end()) return at->second.inventory ? std::optional{*at->second.inventory} : std::nullopt;
    }
    return base_.load(owner);
}

void TransientInventoryRepository::save(const InventorySnapshot& snapshot) {
    check_write(snapshot.owner_id);
    if (save_held(snapshot)) return;
    base_.save(snapshot);
}

uint64_t TransientInventoryRepository::save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) {
    check_write(snapshot.owner_id);
    if (save_held(snapshot)) return snapshot.revision;
    return base_.save_from(snapshot, loaded_revision);
}

void TransientInventoryRepository::check_write(const std::string& owner) const {
    if (write_blocked_ && write_blocked_(owner))
        throw std::logic_error("The carried crate drop must be reconciled before this inventory write");
}

bool TransientInventoryRepository::save_held(const InventorySnapshot& snapshot) {
    std::lock_guard lock(mutex_);
    const auto at = held_.find(snapshot.owner_id);
    if (at == held_.end()) return false;
    // Allocate before changing storage: failed copying cannot partly commit.
    auto staged = std::make_unique<InventorySnapshot>(snapshot);
    if (!staged->backpack.empty() || !staged->equipment.empty() || !staged->quest.empty()) staged->starting_equipment_granted = true;
    // Pointer swap is noexcept on GCC and MSVC; MSVC's map move can allocate.
    at->second.inventory.swap(staged);
    return true;
}

std::pair<std::optional<InventorySnapshot>, bool> TransientInventoryRepository::reread_instance(
    const std::string& owner, const std::string& instance) const {
    std::lock_guard lock(mutex_);
    const auto at = held_.find(owner);
    if (at == held_.end()) throw std::logic_error("The inventory is not a held owner");
    const auto contains = [&](const auto& entries) {
        for (const auto& [slot, item] : entries) if (item.id == instance) return true;
        return false;
    };
    bool registered = false;
    for (const auto& [id, held] : held_) {
        if (!held.inventory) continue;
        const auto& inventory = *held.inventory;
        if (contains(inventory.equipment) || contains(inventory.backpack)) registered = true;
        for (const auto& [bag, entries] : inventory.resource_bags) if (contains(entries)) registered = true;
    }
    return {at->second.inventory ? std::optional{*at->second.inventory} : std::nullopt, registered};
}

}  // namespace aoc::items
