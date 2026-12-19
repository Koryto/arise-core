#pragma once
// What the item givers keep (migration 93): where each placed giver stands (world.item_givers) and which character has taken which giver's item
// (player.item_giver_claims). The interface the component (net/item_givers.h) works against; storage/item_giver_store.h is the Postgres one.
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::storage::pg {
class Session;
}

namespace aoc::item_givers {

/// One placed giver as its row has it.
struct GiverPlacement {
    int64_t id = 0;
    std::string label;      // the kind (config/item-givers.json) and the custom item it gives
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    std::string placed_by;  // the GM's character name, for the log
};

/// `claim_in` found the character's claim on this label already there.
class AlreadyClaimed : public std::runtime_error {
public:
    AlreadyClaimed() : std::runtime_error("the item was claimed already") {}
};

class IItemGiverRepository {
public:
    virtual ~IItemGiverRepository() = default;
    virtual std::vector<GiverPlacement> list() = 0;
    /// Stores a placement; the id it was given.
    virtual int64_t insert(const GiverPlacement& placement) = 0;
    /// False for an id that is not stored.
    virtual bool remove(int64_t id) = 0;
    /// The labels `character_id` has claimed. Read once per character; the component keeps the answer.
    virtual std::set<std::string> claimed(const std::string& character_id) = 0;
    /// The claim, in the CALLER'S open transaction: the companion of the inventory save that gives the item
    /// (PostgresInventoryRepository::with_companion), so the item and the claim commit together or not at all. Throws AlreadyClaimed when the
    /// claim is there already, which rolls that save back.
    virtual void claim_in(aoc::storage::pg::Session& session, const std::string& character_id, const std::string& label) = 0;
};

}  // namespace aoc::item_givers
