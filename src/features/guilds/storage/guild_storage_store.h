#pragma once
// What a guild keeps at a node's Guild Storage Clerk and the ledger of who moved what (migration 39, docs/guilds.md "Guild storage",
// docs/persistence.md "Guilds"). The item columns are item.inventory_items' own, so a deposit and a withdrawal move one item between the
// tables with its instance id, creation state and crate origin untouched (the way WarehouseStore does for a character's warehouse).
//
// A container's rows are rewritten whole. `write_container` and `append_ledger` run in the caller's open transaction:
// PostgresInventoryRepository::with_companion hands it the inventory save's session, which is how a deposit or a withdrawal is ONE
// transaction -- the item is in the inventory or in the guild's storage, never in both and never in neither (the registry,
// item.instances, refuses a second place at COMMIT).
//
// The store names no table (migration 161): it reads with guild.storage_items_of, storage_has_items and storage_ledger_of, and writes with
// guild.storage_container_replace (the items in item.replace_inventory's jsonb shape) and storage_ledger_append.
#include "features/guilds/data/guild_storage_types.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class GuildStorageStore {
public:
    explicit GuildStorageStore(Database& database) : database_(database) {}

    /// The guild's items at `node` by container record, then slot (node 0: the item chunk, the same at every clerk). `guild` is the guild's guid in
    /// 32 hex digits.
    std::map<uint64_t, aoc::guilds::StorageSlots> load(const std::string& guild, uint64_t node);
    /// Whether the guild keeps an item at any node: one indexed query (the table's primary key starts with the guild).
    bool has_items(const std::string& guild);
    /// The newest `kLedgerCapacity` rows of the guild's ledger (every node), oldest first.
    std::vector<aoc::guilds::LedgerEntry> load_ledger(const std::string& guild);

    /// `container` as it is now, its rows replaced; the caller owns the transaction.
    static void write_container(Session& session, const std::string& guild, uint64_t node, uint64_t container,
                                const aoc::guilds::StorageSlots& slots);
    /// Appends a row and deletes the guild's rows beyond the newest `kLedgerCapacity`; the caller owns the transaction. The character
    /// (`entry.player_id`) may be empty.
    static void append_ledger(Session& session, const std::string& guild, const aoc::guilds::LedgerEntry& entry);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
