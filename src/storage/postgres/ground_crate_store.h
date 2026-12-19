#pragma once
// A crate lying on the ground, kept across a restart, a relog and its carrier going away (#646, migration 190): one row of item.ground_crates per crate, the whole
// items::ItemInstance beside who dropped it, where it appeared and came to rest, and the moment the database's clock says it expires. The crate is the WORLD's: the row
// holds no foreign key to its dropper, so deleting the character (or the account) leaves it lying there. World memory (world::DroppedCrates) keeps a steady-clock
// deadline from the seconds a read hands back, as LootPileRow does, so a clock step cannot expire a crate on a running server.
//
// The writes that move a crate between the bag and the ground are the COMPANION of an inventory save (PostgresInventoryRepository::with_companion): `insert` and `take`
// run in the caller's open transaction, which commits the crate leaving the bag and arriving on the ground in one step, or neither. item.ground_crates is under the instance
// registry (migration 31), so the id is in the bag or on the ground, never both at COMMIT.
#include "items/inventory.h"
#include "storage/postgres/connection.h"

#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::storage::pg {

/// A pick-up's `take` found no row: another pick-up got there first, or the crate was removed meanwhile. A std::logic_error, so CharacterPersistence::nothing_committed counts it
/// as a rollback (character_persistence.cpp:31) and the inventory save the take is the companion of goes back with it: the crate is not on the picker's back.
struct GroundCrateGone : std::logic_error {
    using std::logic_error::logic_error;
};

/// A crate as the table keeps it. The key is `item.id`, the id the crate had on the back. The same fields as world::DroppedCrate keeps beside its item, in plain types, so the
/// store depends on neither the world nor the wire.
struct GroundCrateRow {
    aoc::items::ItemInstance item;
    std::string dropped_by_id, dropped_by_name;
    /// The dropper's account (32 hex digits) as the server knew it when the crate came down; "" when unknown.
    std::string dropped_by_account;
    /// Where it came from when not off the dropper's back (a despawning mule's bag); "" for a crate off a back.
    std::string came_from;
    /// Laid down by its carrier's death.
    bool died = false;
    /// Laid down because its crate mule was killed (world::DroppedCrate::mule_died): the crate lies the mule's self-revive cooldown longer than any other. The clock itself is `expires_at`; the
    /// flag is kept so the crate that comes back from its row is the crate that lay there.
    bool mule_died = false;
    /// Laid down from the saddle bags of a mule that was killed, or put away while its owner lay dead (world::DroppedCrate::mule_lost): loot, as a death's crate is (world::crate_is_loot).
    bool mule_lost = false;
    /// Where the actor appeared, the angle it is drawn at (degrees) and where it came to rest (world::CrateLanding).
    std::array<double, 3> spawn{};
    double yaw = 0;
    std::array<double, 3> rest{};
    /// What `load` and `find` fill in: the seconds left on the crate's expiry as of the moment it was read (0 or less for a crate `find` returns past its deadline). `insert`
    /// takes the seconds as an argument and ignores this.
    double remaining_seconds = 0;
    /// The drop this row is: the database's own `dropped_at`, as the microseconds since the epoch (an integer, so no DateStyle or TimeZone can change it); 0 = no row. `load` and `find` fill it in, `insert` returns it and ignores this.
    /// A crate that is laid, picked up and laid again is the same instance id under two drops with two of these, so a delete that must hit one drop only (`remove`) names it.
    int64_t dropped_at = 0;
};

class GroundCrateStore {
public:
    explicit GroundCrateStore(Database& database) : database_(database) {}

    /// A crate laid on the ground, written in the CALLER'S open transaction, which then commits it or takes it back: it is the companion of the inventory save that takes the crate
    /// off the back (or of the mule's bag or the vehicle's store that gave it up). `expiry_seconds` is measured from now on the database's clock: the one 12-hour clock, from
    /// the moment the crate touched the ground. An id that has a row is the database's own refusal (23505), and nothing is written. Returns the row's `dropped_at` (GroundCrateRow::dropped_at):
    /// the caller keeps it with the crate in memory, and the expiry deletes the row of that drop with it.
    static int64_t insert(Session& session, const GroundCrateRow& crate, double expiry_seconds);

    /// A crate picked up, in the caller's open transaction: the row goes in the transaction that puts the crate on the picker's back. GroundCrateGone when it has no row. It does not
    /// look at the expiry: a pick-up the game thread has claimed is not refused by a deadline a few milliseconds off the memory clock's.
    static void take(Session& session, const std::string& instance_id);

    /// The row of one DROP of a crate gone without a pick-up -- its time ran out in memory. `dropped_at` is the drop's (what `insert` returned, or `load`/`find` read): a row of the same
    /// instance id that a later drop wrote has another and is left alone, so a stale crate that expires in memory cannot delete the crate that was laid again after it. Nothing happens when
    /// no row is of that drop. A `dropped_at` of 0 is std::invalid_argument, and nothing is deleted.
    void remove(const std::string& instance_id, int64_t dropped_at);

    /// Every crate still lying there, for the restore at start-up. Expired rows are deleted first, not returned: a crate whose 12 hours ran out while the server was down never comes
    /// back, the same as one that expired while it was up. One row that cannot be read (an item that is not an item any more) is left out and said, where every other crate comes back.
    std::vector<GroundCrateRow> load();

    /// One crate as it is stored right now, or nothing when it has no row. It does not look at the expiry either (see `take`).
    std::optional<GroundCrateRow> find(const std::string& instance_id);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
