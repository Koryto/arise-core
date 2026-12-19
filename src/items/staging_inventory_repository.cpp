#include "items/staging_inventory_repository.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace aoc::items {

std::optional<InventorySnapshot> StagingInventoryRepository::load(const std::string& owner) const {
    return base_.load(owner);
}

void StagingInventoryRepository::save(const InventorySnapshot& snapshot) {
    record(StagedInventory{snapshot, std::nullopt});
}

uint64_t StagingInventoryRepository::save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) {
    record(StagedInventory{snapshot, loaded_revision});
    return snapshot.revision;
}

const StagedInventory* StagingInventoryRepository::find(const std::string& owner) const {
    const auto at = std::find_if(staged_.begin(), staged_.end(),
                                 [&](const StagedInventory& entry) { return entry.snapshot.owner_id == owner; });
    return at == staged_.end() ? nullptr : &*at;
}

void StagingInventoryRepository::record(StagedInventory entry) {
    if (entry.snapshot.owner_id.empty()) throw std::invalid_argument("An inventory needs an owner");
    if (find(entry.snapshot.owner_id))
        throw std::logic_error("The inventory of " + entry.snapshot.owner_id +
                               " was staged already: a second save would not have seen the first");
    staged_.push_back(std::move(entry));
}

}  // namespace aoc::items
