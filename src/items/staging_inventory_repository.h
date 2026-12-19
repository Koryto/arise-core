#pragma once
// Inventory changes made and held back, so that the changes of several owners can be stored together or not at all.
//
// An InventorySession step or an EquipmentService call saves what it changed at once, and to one owner. A trade
// changes two owners that must stand or fall together (docs/player-trade.md section 14, "The stored step"), so its
// steps run against this repository instead of the real one: loads come from the real one, a save writes nothing, and
// the repository keeps what each owner was saved as, with the revision that save was derived from. Whoever owns the
// transaction takes those records and stores them in one commit (PostgresInventoryRepository::save_together,
// CharacterPersistence::store_trade).
//
// TransientInventoryRepository cannot do this: an owner it holds starts empty, and an owner it does not hold is saved
// to the base at once.
//
// An owner is saved once. A second save would have been derived from the base's inventory, not from the first save,
// and would overwrite it, so it is refused rather than lost.
#include "items/inventory_session.h" // IInventoryRepository

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::items {

// What one owner was saved as and the revision it was derived from: the revision the stored inventory is compared with
// when this one is stored (item.replace_inventory raises AR002 when they differ). Empty for a save that named none
// (IInventoryRepository::save), which stores without the comparison.
struct StagedInventory {
    InventorySnapshot snapshot;
    std::optional<uint64_t> loaded_revision;
};

class StagingInventoryRepository final : public IInventoryRepository {
public:
    explicit StagingInventoryRepository(IInventoryRepository& base) : base_(base) {}

    // The base's inventory, always: a save made here is not read back.
    std::optional<InventorySnapshot> load(const std::string& owner) const override;
    // Records `snapshot`; the base never sees it. Throws, recording nothing, for an owner saved before here.
    void save(const InventorySnapshot& snapshot) override;
    // Records `snapshot` with `loaded_revision`, and returns the revision the session adopts: the snapshot's own, which
    // is what the stored inventory carries after a save derived from `loaded_revision` that nobody raced.
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override;

    // Everything saved so far, one entry per owner, in the order the owners were first saved.
    const std::vector<StagedInventory>& staged() const { return staged_; }
    // The owner's entry, or nothing when it was not saved. Valid until the next save.
    const StagedInventory* find(const std::string& owner) const;

private:
    void record(StagedInventory entry);

    IInventoryRepository& base_;
    std::vector<StagedInventory> staged_;
};

}  // namespace aoc::items
