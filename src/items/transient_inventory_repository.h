#pragma once
// A test player bot has no character row, so its inventory cannot be saved to
// the tables (inventories.character_id references characters). This repository
// keeps the inventories of the owners it was told about in memory and hands
// every other owner to the real repository unchanged.
#include "items/inventory_session.h" // IInventoryRepository

#include <map>
#include <memory>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace aoc::items {

class TransientInventoryRepository final : public IInventoryRepository {
public:
    explicit TransientInventoryRepository(IInventoryRepository& base) : base_(base) {}

    /// From now on `owner`'s inventory lives in memory only, starting empty.
    void hold(const std::string& owner);
    /// The owner goes back to the real repository and its in-memory items are gone.
    void release(const std::string& owner);
    bool holds(const std::string& owner) const;
    void set_write_blocked(std::function<bool(const std::string&)> blocked) { write_blocked_ = std::move(blocked); }
    // Defer logout release while a transfer still needs its owner proof.
    void finish_releases();
    std::pair<std::optional<InventorySnapshot>, bool> reread_instance(const std::string& owner,
                                                                    const std::string& instance) const;

    std::optional<InventorySnapshot> load(const std::string& owner) const override;
    void save(const InventorySnapshot& snapshot) override;
    /// A held owner's guarded save is the memory save (nothing to compare against); everyone else's reaches the base's
    /// revision-guarded save. Without this the interface's default ran `save`, which is unconditional.
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override;

private:
    IInventoryRepository& base_;
    mutable std::mutex mutex_;
    struct Held { std::unique_ptr<InventorySnapshot> inventory; bool releasing = false; };
    std::map<std::string, Held> held_;
    std::function<bool(const std::string&)> write_blocked_;
    void check_write(const std::string& owner) const;
    bool save_held(const InventorySnapshot& snapshot);
};

}  // namespace aoc::items
