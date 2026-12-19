#pragma once
// A ground loot pile a harvest's leftover items sat in, kept across a
// restart the way a character's own inventory already is (docs/persistence.md,
// docs/gathering-wire.md "Ground LootPile"). One row per pile plus one row
// per item, the same shape `inventory_items` already uses for an inventory's
// items, so one slot taken (`remove_item`), part of a slot taken
// (`set_item_quantity`) or the pile emptying entirely
// (`remove`) is one statement rather than a whole-pile rewrite -- unlike a
// skill build or an action bar, nothing here is ever replaced whole after it
// is first minted.
//
// The store names no table (migration 153): every read and write is an item.loot_pile* function (loot_pile_store.cpp), run in the caller's transaction where the
// caller has one.
//
// A killed player's ash pile (docs/player-death-ashes.md) is a row of the same two tables: `kind` says whose it is to take
// (world::LootPileKind), `owner_name`, `owner_corrupted` and `yaw` are what it is drawn with, and a pile item's `item` column holds the whole
// items::ItemInstance (items::item_json's shape), so a piled item keeps the GUID, durability and creation state it had
// in the bag -- where an ordinary pile's null `item` is a fresh roll that a take mints into a new instance.
#include "storage/postgres/connection.h"
#include "world/loot_pile.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::storage::pg {

/// A slot the caller's memory says holds `expected` of an item is gone from the pile's rows, or holds another count: remove_item and set_item_quantity refuse it, so the
/// transaction they are the companion of (a take from a pile: loot_piles.inl) takes back the inventory half too and nothing is granted from a slot that is not there. A
/// std::logic_error, so CharacterPersistence::nothing_committed counts it as a rollback (character_persistence.cpp:31).
struct LootPileRowsDiffer : std::logic_error {
    using std::logic_error::logic_error;
};

/// A pile is inserted under an id that has a row already (LootPileStore::insert_new): nothing is written. A std::logic_error, so CharacterPersistence::nothing_committed counts it as
/// a rollback, as the transaction it is the companion of is taken back whole; a killed player's death meets it when an earlier try of the same death committed after all, and reads
/// the pile from the row (PlayerAshes).
struct LootPileExists : std::logic_error {
    using std::logic_error::logic_error;
};

// A pile as `load()` hands it back: the domain object plus the world
// position and lifetime a `world::LootPile` does not itself carry (those
// belong to the actor the pile is registered as, in loot_piles.inl, not to
// the pile's own contents).
struct LootPileRow {
    std::string id;
    aoc::world::LootPile pile;
    double x = 0, y = 0, z = 0;
    // The angle the pile is drawn at, as `insert_new` was given it (0 for every pile written before migration 134, and for an ordinary pile).
    double yaw = 0;
    // Seconds left on the pile's expiry, as of the moment it was read --
    // steady-clock-relative once the caller re-registers it, the way
    // `expires_at`'s wall-clock deadline never survives a restart directly.
    double remaining_seconds = 0;
};

/// The header and the items of `pile` as the item.loot_pile_replace / loot_pile_insert_new functions take them (migration 153): the header values in `$3`..`$10` (kind, owner name, whether the owner was
/// corrupted, x, y, z, yaw, expiry seconds) and `$11` the items, `[{"slot", "instance_id", "item_id", "variation_id", "quantity", "quality", "item"}]`. `item` is the whole instance of a player's pile
/// item and absent for a fresh roll (SQL NULL); its quantity column beside it is the count (load reads that one). The position and the yaw are written as text a `double precision` column reads
/// back to the same bits (a socket's fractional centimetres are what a treasure dig compares the row it reads back with), so `[5]`..`[8]` are x, y, z, yaw at full precision.
Parameters loot_pile_parameters(const std::string& id, const aoc::world::LootPile& pile, double x, double y, double z, double yaw, double expiry_seconds);

class LootPileStore {
public:
    explicit LootPileStore(Database& database) : database_(database) {}

    // Writes a freshly minted ordinary pile whole, inside one transaction: the header
    // row and every item, or neither. `expiry_seconds` is measured from now,
    // the same way `LootPile::kDefaultExpirySeconds` already is in memory. An id that
    // has a row has it replaced whole. The pile is drawn at yaw 0, as a harvest's leftover always is.
    void save(const std::string& id, const aoc::world::LootPile& pile,
              double x, double y, double z, double expiry_seconds);
    // A killed player's pile, written in the CALLER'S open transaction, which then commits it or takes it back: the pile is the companion of the inventory save that
    // takes the items out of the bags (PostgresInventoryRepository::with_companion), so the items are in the pile and gone from the bags, or neither. `yaw` is the angle it is
    // drawn at. For an id that has no row: an id that has one is LootPileExists and nothing is written, where `save` replaces the pile whole. A killed player's pile is minted
    // once a death and written by insert_new: a try made again over a COMMIT that landed late (the answer lost, the read-back early) must not wipe the pile that commit made
    // while it takes the same stacks a second time.
    static void insert_new(Session& session, const std::string& id, const aoc::world::LootPile& pile,
                           double x, double y, double z, double expiry_seconds, double yaw);

    // The three below are written in the caller's open transaction: a take from a pile is the inventory save that grants the item, and the pile's
    // rows change as its companion (PostgresInventoryRepository::with_companion, loot_piles.inl), so the item is granted and gone from the pile,
    // or neither.
    //
    // One slot taken: the row that item's take already erased from the
    // in-memory pile. `expected_quantity` is what the caller's memory says the
    // slot holds: a slot that is gone, or holds another count, is
    // LootPileRowsDiffer, and nothing is deleted.
    static void remove_item(Session& session, const std::string& id, uint32_t slot, uint32_t expected_quantity);

    // A partial take: the slot survives with fewer items, same row, same
    // instance id -- the schema's `check (quantity > 0)` (schema.h) is why
    // this is never called with zero; a take down to zero erases the slot
    // via `remove_item` instead. `expected_quantity` is checked as for `remove_item`.
    static void set_item_quantity(Session& session, const std::string& id, uint32_t slot, uint32_t expected_quantity, uint32_t quantity);

    // The whole pile gone -- emptied by a take or destroyed by expiry. The
    // cascade on `loot_pile_items.pile_id` takes its items with it.
    void remove(const std::string& id) {
        auto session = database_.session();
        remove(session, id);
    }
    static void remove(Session& session, const std::string& id);

    /// Every killed-player pile (kind Player) of `character_id` except `keep_id` gone from the rows, their items with them: a new death's pile replaces the earlier ones.
    void remove_player_piles_except(const std::string& character_id, const std::string& keep_id);

    // Every pile still alive, for `restore_loot_piles()` at startup
    // (loot_piles.inl). Expired rows are deleted first, not returned: a pile
    // whose 300s ran out while the server was down never comes back, the
    // same as one that expired while it was up.
    std::vector<LootPileRow> load();

    /// One pile as it is stored right now, items included, or nothing when it has no row (never saved, emptied, or past its expiry). A take whose outcome is not known
    /// reads the pile back with it (loot_piles.inl), and so does a killed player's pile after a commit whose acknowledgement was lost (GameServer::PlayerAshesRelay).
    std::optional<LootPileRow> find(const std::string& id);

    /// A new pile's save whose answer was lost (audit ECON-02): `save` holds the pile's commit gate (an advisory lock) to its COMMIT, and these wait for that
    /// gate before they read or delete, so a COMMIT still in flight cannot land after them; they do not wait (game thread) and throw when the gate is held
    /// or the database fails. `row_after_save`: whether the row is there; `remove_after_save`: the row gone, if there is one.
    bool row_after_save(const std::string& id);
    void remove_after_save(const std::string& id);

private:
    Database& database_;
};
}
