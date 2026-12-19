#pragma once
// What a character carries (docs/persistence.md, docs/inventory-domain.md).
//
// The JSON repository wrote one file per character and rewrote it whole on
// every change, which made a move between two containers safe only because a
// single file held both ends of it. The tables keep that guarantee where it
// belongs: the header row and every item are written inside one transaction,
// so an interrupted save leaves the previous inventory standing rather than a
// backpack that lost the item its equipment slot never received.
#include "items/inventory.h"
#include "items/inventory_cache.h"
#include "items/inventory_ledger.h" // require_unique_instances
#include "items/inventory_session.h" // IInventoryRepository
#include "items/staging_inventory_repository.h" // StagedInventory
#include "storage/postgres/connection.h"
#include "storage/postgres/item_reason.h"

#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::items {

class PostgresInventoryRepository final : public IInventoryRepository {
public:
    explicit PostgresInventoryRepository(aoc::storage::pg::Database& database) : database_(database) {}
    // An owner `blocked` names is not written (the carried crate drop, CarriedCrateDrop::writes_blocked): save,
    // save_from and save_together throw std::logic_error before a statement is sent, which nothing_committed reads
    // as nothing stored. Guards direct/companion saves as well as saves through the bot facade. store_staged is
    // static and runs on the marketplace worker, so it cannot ask: the game thread's plan refuses a blocked owner
    // first (GameServer::marketplace_plannable).
    // Configure before use; inventory access follows the server's serialized callers.
    void set_write_blocked(std::function<bool(const std::string&)> blocked) { write_blocked_ = std::move(blocked); }

    // The cache (docs/persistence.md "Inventory cache"): a character the server attached at login (`attach`) is
    // answered from memory; everyone else, and an attached character whose entry is empty, reads the database.
    // Every load is a copy, so the caller's staged changes never touch the entry.
    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        if (auto cached = cache_.get(owner)) return cached;
        auto stored = load_stored(owner);
        if (stored) cache_.put(*stored);  // filled only for an attached owner
        return stored;
    }

    // Login: from here until `detach` this character's inventory is cached; the next load (the login's own) fills it.
    // Attaching again (a relog) starts from the database. Logout and teardown call `detach`.
    void attach(const std::string& owner) { cache_.attach(owner); }
    void detach(const std::string& owner) { cache_.detach(owner); }
    const aoc::items::InventoryCache& cache() const { return cache_; }
    // The cache takes what a worker's committed step stored (the snapshot at the revision the commit returned): ignored for an owner that is
    // not attached and for a revision older than the entry's (InventoryCache::put). Game thread only, like every other use of the cache.
    void adopt_stored(InventorySnapshot stored) { cache_.put(std::move(stored)); }

    // The entry emptied and read again from the database: what a save does itself when the database says AR002 (below). Offered to the writer of a transaction whose OUTCOME IS UNKNOWN -- the
    // connection died around the COMMIT, so the entry may hold the inventory as it was while the database holds it as it became (docs/persistence.md "The AR002 contract") -- so that memory is
    // the database's before anything else reads it, rather than at the next save's AR002. Nothing for a character that is not attached. Best effort, as AR002's own read is: a read that fails
    // leaves the entry empty and the next load reads it.
    void resync(const std::string& owner) {
        if (!cache_.attached(owner)) return;
        cache_.invalidate(owner);
        try { load(owner); } catch (const std::exception&) { /* stays empty; the next load reads it */ }
    }

    // A carried-crate removal with a lost reply: the owner's complete inventory
    // and the original instance's presence ANYWHERE in storage in one snapshot.
    // Invalidate only this owner's cache before reading; failed reads leave it
    // empty. The registry and rows must not come from different committed states.
    std::pair<std::optional<InventorySnapshot>, bool> reread_instance(const std::string& owner,
                                                                    const std::string& instance) {
        cache_.invalidate(owner);
        auto session = database_.session();
        {
            // The removal's commit gate (lock_commit), tried in a transaction of its own: the read's
            // snapshot below is taken after it, so a COMMIT that held the gate is visible to it.
            aoc::storage::pg::Transaction gate(session);
            if (!try_lock_commit(session, owner))
                throw aoc::storage::pg::DatabaseError("The crate removal's transaction is still completing");
            gate.commit();
        }
        aoc::storage::pg::Transaction transaction(session);
        session.exec("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY");
        auto inventory = load_stored(session, owner);
        const bool registered = !session.exec("select 1 from item.instances where instance_id = $1", {instance}).empty();
        transaction.commit();
        if (inventory) cache_.put(*inventory);
        return {std::move(inventory), registered};
    }

    // Paired protection for an outcome-unknown write: an explicit transaction calls lock_commit after its
    // inventory statement and before COMMIT. resync_after_commit tries that same per-owner lock before it
    // reads the stored snapshot, so a COMMIT whose answer was lost cannot land after the read-back.
    // False means that transaction still holds the lock: retry later, without blocking the game thread.
    // A failure before lock_commit returned never sent COMMIT and cannot leave a durable late write.
    static void lock_commit(aoc::storage::pg::Session& session, const std::string& owner);
    // The read-back side of that gate, inside the caller's transaction: false while another transaction holds it.
    static bool try_lock_commit(aoc::storage::pg::Session& session, const std::string& owner);
    bool resync_after_commit(const std::string& owner);

    // A write that must land in the next save's transaction or not at all: a warehouse deposit or withdrawal moves an
    // item between inventory_items and warehouse_items, and one transaction is what keeps it from being in both or
    // neither (docs/warehouse.md "Persistence"). `operation` runs the inventory change (which saves once);
    // `companion` runs inside that save's transaction, after the inventory rows. Throws when `operation` did not save.
    using Companion = std::function<void(aoc::storage::pg::Session&)>;
    void with_companion(Companion companion, const std::function<void()>& operation) {
        companion_ = std::move(companion);
        struct Clear { Companion& c; ~Clear() { c = nullptr; } } clear{companion_};
        operation();
        if (companion_) throw aoc::storage::pg::DatabaseError("The inventory change saved nothing for the companion write");
    }

    // Why the saves `operation` makes moved what they moved, written beside every ledger row they book
    // (docs/item-ledger.md): what the caller knows and the inventory does not -- a purchase and a loot both end as an
    // instance that was not there before. The tag is the reason (item_reason.h), the game master that acted (exactly for
    // the gm_* reasons) and which minted instance came from which (`from`). item.replace_inventory derives the rows itself
    // and takes the first two as its p_reason and p_actor, the third inside p_items. A save made outside any with_reason
    // books 'unspecified' -- never refused, losing loot over bookkeeping is worse -- and warns when it moved something
    // (replace, save_together). When `operation` returns or throws, the tag before the call is back: a nested with_reason
    // names its own saves, and the outer operation's later saves keep the outer tag.
    // Returns what `operation` returns, so a grant's result can be bound at the call.
    template <class Operation>
    auto with_reason(aoc::storage::pg::ItemTag tag, Operation&& operation) -> decltype(operation()) {
        struct Restore {
            std::optional<aoc::storage::pg::ItemTag>& r;
            std::optional<aoc::storage::pg::ItemTag> previous;
            ~Restore() { r = std::move(previous); }
        } restore{reason_, std::exchange(reason_, std::move(tag))};
        return operation();
    }

    // An unconditional replace: no loaded revision to compare against (the importer, tests). The stored revision
    // moves by one whatever `snapshot.revision` says.
    void save(const InventorySnapshot& snapshot) override { store(snapshot, std::nullopt); }

    // The save every inventory change goes through (InventorySession::commit): item.replace_inventory (migration 30,
    // docs/persistence.md "Database functions") locks the character's header, raises AR002 (kStaleRevision) when
    // another writer saved since `loaded_revision` was read, and rewrites only the rows that differ. One call, one
    // round trip; the revision it returns is the one the session adopts after the commit.
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override {
        return store(snapshot, loaded_revision);
    }

    // Several owners' inventories saved in ONE transaction, with the writes that must stand or fall with them: the two
    // sides of a trade, and the wallets of both (docs/player-trade.md section 14, "The stored step"). `owners` are what a
    // StagingInventoryRepository recorded: each a snapshot and the revision it was derived from. One Session and one
    // Transaction; the owners are saved in owner-id order, each by the statement `replace` runs (item.replace_inventory,
    // which also books the item ledger, with the reason of `with_reason`), and then `companion` runs in the same
    // transaction -- and the caller's own writes with it must lock in owner-id order too (the wallet rows after all the
    // inventory headers), or two trades of the same players could wait for each other. Nothing here is cached before the
    // commit: each owner's entry takes its snapshot, with the revision the database returned, only after it.
    //   - Committed: all of it is stored and every entry holds what was stored.
    //   - Stale: some owner's stored revision was not the one its snapshot was derived from (AR002, another writer got
    //     there first). Rolled back, nothing stored; every owner's entry is read again from the database, after the
    //     transaction ended, and the caller is told rather than handed the exception (it is not retried).
    //   - Anything else is thrown, rolled back and with every entry as it was: a debit past a balance (AR001) from the
    //     companion, an instance held twice (23505), an owner without an id or listed twice, a dropped connection. A
    //     connection that dies around the COMMIT leaves the outcome open (CharacterPersistence::nothing_committed): the
    //     entries are then as before the call and the writer reads them again (`resync`).
    // `owners` may be one or none: the companion then runs alone in the transaction. Refused, nothing stored, while a
    // `with_companion` is pending -- that companion would be dropped and reported after the commit -- and, before a
    // connection is borrowed, when any owner is write-blocked (`set_write_blocked`).
    // An instance never changes owner under its own id: item.inventory_items' unique (instance_id) (schema.h:686) is
    // checked on every row, so an id still held by an owner saved later in the call fails with 23505 and nothing is
    // stored. A received item gets a new Guid unless it joins an equal held stack (docs/player-trade.md:3078-3080).
    enum class SavedTogether { Committed, Stale };
    SavedTogether save_together(std::vector<StagedInventory> owners, const Companion& companion);

    // One owner's StagedInventory stored inside the caller's transaction, by the statement `replace` runs
    // (item.replace_inventory, which books the item ledger with `reason`), revision guarded: AR002 (kStaleRevision) is
    // thrown when the stored revision is not `staged.loaded_revision`, and a staged inventory without one is refused
    // (invalid_argument) rather than stored unconditionally. Returns the revision stored. Static and touching no
    // `companion_`, `reason_` or `cache_` (unsynchronised members): a worker thread calls it on its own session. The
    // caller owns the commit, and the cache of the game thread's repository is its to resync afterwards (`resync`).
    // Static, it cannot see `set_write_blocked`'s block: a blocked owner's job is refused when the game thread plans
    // it (GameServer::marketplace_plannable).
    static uint64_t store_staged(aoc::storage::pg::Session& session, const StagedInventory& staged,
                                 const std::optional<aoc::storage::pg::ItemTag>& tag);

    // The columns after the key prefix, shared with the stores that keep items of their own
    // (WarehouseStore): inventory_items' instance_id .. node_purchased_from, from column `first` of the row.
    static ItemInstance read_item(const aoc::storage::pg::Result& rows, int row, int first = 3) {
        ItemInstance item{rows.text(row, first), {rows.identifier(row, first + 1), rows.identifier(row, first + 2)},
                          std::nullopt, static_cast<uint32_t>(rows.unsigned_integer(row, first + 3))};
        if (!item.quantity) throw std::invalid_argument("Invalid stack quantity");
        // A row written before items recorded their creation keeps that
        // unknown state explicitly; reading one must not invent a quality or
        // refill durability.
        if (!rows.null(row, first + 4)) {
            item.creation = ItemCreationState{static_cast<uint32_t>(rows.unsigned_integer(row, first + 4)),
                                              static_cast<float>(rows.real(row, first + 5)), rows.identifier(row, first + 6)};
            item.creation->validate();
        }
        // A traded item's origin (migration 40): the crate's own GUID and the
        // node it came from, either or both; null for every other item.
        const bool crate = !rows.null(row, first + 7) && !rows.text(row, first + 7).empty();
        const bool node = !rows.null(row, first + 8);
        if (crate || node)
            item.crate = CrateOrigin{crate ? rows.text(row, first + 7) : "", node ? rows.identifier(row, first + 8) : 0};
        // A sport-fishing crate's FishLength and FishWeight (migrations 56, 58 and 59), the column after
        // node_purchased_from when the select names it custom_data; null for every other item. By name, not by
        // count: the guild ledger's row goes on past node_purchased_from with its own `at`.
        if (rows.columns() > first + 9 && rows.column_name(first + 9) == "custom_data" && !rows.null(row, first + 9))
            item.custom_data = custom_data_of(rows.text(row, first + 9));
        if (rows.column_name(first + 10) == "enchantment") {
            const auto level = rows.integer(row, first + 10);
            if (level < 0) throw std::invalid_argument("Invalid enchantment level");
            item.enchantment = static_cast<uint32_t>(level);
        } else if (rows.column_name(first + 9) == "enchantment") {
            const auto level = rows.integer(row, first + 9);
            if (level < 0) throw std::invalid_argument("Invalid enchantment level");
            item.enchantment = static_cast<uint32_t>(level);
        }
        return item;
    }

    // The containers stacks live in, as the `container` column spells them;
    // equipment is not slot-indexed like the others, so its equip slot is the
    // `slot` itself. The quest storage (3, migration 82) is the quest items'
    // (docs/inventory-domain.md "Quest items"), bag_slot 0.
    static constexpr uint64_t kBackpack = 0, kEquipment = 1, kResourceBag = 2, kQuest = 3;

    // Puts one stored row's item where its `container` says, as load_stored reads it; scan_oversized_stacks reads
    // its rows the same way. An unknown container is an error.
    static void place(InventorySnapshot& snapshot, uint64_t container, EquipSlot bag_slot, uint32_t slot,
                      ItemInstance item) {
        switch (container) {
            case kBackpack: snapshot.backpack.emplace(slot, std::move(item)); break;
            case kEquipment: snapshot.equipment.emplace(static_cast<EquipSlot>(slot), std::move(item)); break;
            case kResourceBag: snapshot.resource_bags[bag_slot].emplace(slot, std::move(item)); break;
            case kQuest: snapshot.quest.emplace(slot, std::move(item)); break;
            default: throw aoc::storage::pg::DatabaseError("Unknown inventory container");
        }
    }

    // The rows as they are in the database, read on the caller's session (a worker's own connection, or inside its
    // transaction): touches no cache_ and no other member, so it is safe off the game thread.
    static std::optional<InventorySnapshot> load_stored(aoc::storage::pg::Session& session, const std::string& owner) {
        const auto header = session.exec("select class_name, backpack_capacity, starting_equipment_granted, revision"
                                         "  from inventories where character_id = $1", {owner});
        if (header.empty()) return std::nullopt;
        InventorySnapshot snapshot;
        snapshot.owner_id = owner;
        snapshot.class_name = header.text(0, 0);
        snapshot.backpack_capacity = static_cast<uint32_t>(header.unsigned_integer(0, 1));
        snapshot.starting_equipment_granted = header.boolean(0, 2);
        snapshot.revision = header.unsigned_integer(0, 3);

        const auto items = session.exec(
            "select container, bag_slot, slot, instance_id, item_id, variation_id, quantity,"
            "       quality, durability, creation_time, crate_guid, node_purchased_from, custom_data, enchantment"
            "  from inventory_items where character_id = $1 order by container, bag_slot, slot", {owner});
        for (int row = 0; row < items.rows(); ++row) {
            const auto container = items.unsigned_integer(row, 0);
            const auto bag_slot = static_cast<EquipSlot>(items.unsigned_integer(row, 1));
            const auto slot = static_cast<uint32_t>(items.unsigned_integer(row, 2));
            place(snapshot, container, bag_slot, slot, read_item(items, row));
        }
        return snapshot;
    }

    // One item's object appended to the jsonb array `out` (which starts with "["), in the shape item.replace_inventory's p_items has; the warehouse's
    // functions (migration 148) take the same shape. Public for WarehouseStore.
    static void add_json_item(std::string& out, uint64_t container, uint64_t bag_slot, uint32_t slot,
                              const ItemInstance& item, const aoc::storage::pg::Lineage& from);

private:
    // The rows as they are in the database, whatever the cache holds.
    std::optional<InventorySnapshot> load_stored(const std::string& owner) const {
        auto session = database_.session();
        return load_stored(session, owner);
    }

    // The refusal `set_write_blocked` asks for, made before anything is built or sent.
    void check_write(const std::string& owner) const {
        if (write_blocked_ && write_blocked_(owner))
            throw std::logic_error("The carried crate drop must be reconciled before this inventory write");
    }

    // replace(), then the cache: the entry takes the saved snapshot with the revision the database returned only after
    // the commit, so a refusal (AR001 from a companion, 23505 at the commit, a stale revision, a dropped
    // connection) leaves it as it was. AR002 means another writer changed the row behind the cache: the entry is
    // emptied and read again at once, and the caller still sees the exception (the action fails; it is not retried).
    uint64_t store(const InventorySnapshot& snapshot, std::optional<uint64_t> expected) {
        check_write(snapshot.owner_id);
        uint64_t stored = 0;
        try {
            stored = replace(snapshot, expected);
        } catch (const aoc::storage::pg::DatabaseError& error) {
            if (error.is(aoc::storage::pg::kStaleRevision)) resync(snapshot.owner_id);
            throw;
        }
        InventorySnapshot committed = snapshot;
        committed.revision = stored;
        cache_.put(std::move(committed));
        return stored;
    }

    // The statement every save runs, split in the two halves that `replace` and `save_together` share (the bodies are
    // in inventory_repository.cpp). `replace_values` checks the snapshot and builds the statement's parameters before
    // any connection is borrowed; `run_replace` sends the one statement on a session and returns the revision stored.
    uint64_t replace(const InventorySnapshot& snapshot, std::optional<uint64_t> expected);
    void warn_if_untagged(const InventorySnapshot& snapshot) const;
    static aoc::storage::pg::Parameters replace_values(const InventorySnapshot& snapshot,
                                                       std::optional<uint64_t> expected,
                                                       const std::optional<aoc::storage::pg::ItemTag>& tag);
    static uint64_t run_replace(aoc::storage::pg::Session& session, const aoc::storage::pg::Parameters& values);

    // The items as item.replace_inventory's p_items: a jsonb array with one object per row of inventory_items.
    // A minted instance of the tag's lineage carries "from_instance" (the ledger's lineage column).
    static std::string items_json(const InventorySnapshot& snapshot, const aoc::storage::pg::Lineage& from);

    aoc::storage::pg::Database& database_;
    Companion companion_;
    std::function<bool(const std::string&)> write_blocked_;
    std::optional<aoc::storage::pg::ItemTag> reason_;
    mutable aoc::items::InventoryCache cache_;
};
}
