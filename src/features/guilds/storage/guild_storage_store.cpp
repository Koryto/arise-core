#include "features/guilds/storage/guild_storage_store.h"

#include "storage/postgres/inventory_repository.h"

#include <stdexcept>

namespace aoc::storage::pg {

using aoc::guilds::LedgerEntry;
using aoc::guilds::LedgerOperation;
using aoc::guilds::StorageSlots;
using aoc::items::PostgresInventoryRepository;

std::map<uint64_t, StorageSlots> GuildStorageStore::load(const std::string& guild, uint64_t node) {
    auto session = database_.session();
    std::map<uint64_t, StorageSlots> out;
    const auto items = session.exec("select * from guild.storage_items_of($1, $2::numeric)", {guild, std::to_string(node)});
    for (int row = 0; row < items.rows(); ++row)
        out[items.identifier(row, 0)].emplace(static_cast<uint32_t>(items.unsigned_integer(row, 1)),
                                              PostgresInventoryRepository::read_item(items, row, 2));
    return out;
}

bool GuildStorageStore::has_items(const std::string& guild) {
    auto session = database_.session();
    return session.exec("select guild.storage_has_items($1)", {guild}).boolean(0, 0);
}

std::vector<LedgerEntry> GuildStorageStore::load_ledger(const std::string& guild) {
    auto session = database_.session();
    std::vector<LedgerEntry> out;
    // The newest rows, then oldest first.
    const auto rows = session.exec("select * from guild.storage_ledger_of($1, $2::integer)", {guild, std::to_string(aoc::guilds::kLedgerCapacity)});
    for (int row = rows.rows() - 1; row >= 0; --row) {
        LedgerEntry entry;
        entry.player_id = rows.text(row, 0);
        entry.player_name = rows.text(row, 1);
        entry.operation = static_cast<LedgerOperation>(rows.integer(row, 2));
        entry.node = rows.identifier(row, 3);
        entry.container = rows.identifier(row, 4);
        entry.slot = static_cast<int32_t>(rows.integer(row, 5));
        entry.item = PostgresInventoryRepository::read_item(rows, row, 6);
        entry.at = rows.integer(row, 16);
        out.push_back(std::move(entry));
    }
    return out;
}

void GuildStorageStore::write_container(Session& session, const std::string& guild, uint64_t node, uint64_t container,
                                        const StorageSlots& slots) {
    // node 0 is the item chunk, the guild's at every clerk (GuildStorageService::kGuildWideNode); a material tab names its node.
    if (guild.empty() || !container) throw std::invalid_argument("A guild container needs its guild and record");
    // The function deletes the container's rows and inserts these in one call (migration 161), in the caller's transaction; no slots is the container emptied.
    std::string items = "[";
    for (const auto& [slot, item] : slots) {
        if (item.id.empty()) throw std::invalid_argument("A guild storage item needs its instance id");
        PostgresInventoryRepository::add_json_item(items, 0, 0, slot, item, {});
    }
    session.exec("select guild.storage_container_replace($1, $2::numeric, $3::numeric, $4::jsonb)",
                 {guild, std::to_string(node), std::to_string(container), items + "]"});
}

void GuildStorageStore::append_ledger(Session& session, const std::string& guild, const LedgerEntry& entry) {
    const auto& item = entry.item;
    if (item.id.empty() || !entry.node || !entry.container) throw std::invalid_argument("A ledger row needs its item, node and container");
    if (item.creation) item.creation->validate();
    const bool crate = item.crate && !item.crate->crate_guid.empty();
    const bool node = item.crate && item.crate->node_purchased_from;
    // The row, then the guild's rows beyond the newest kLedgerCapacity deleted, in one call (migration 161).
    session.exec(
        "select guild.storage_ledger_append($1, $2::numeric, $3, $4, $5::smallint, $6::numeric, $7::integer, $8, $9::numeric, $10::numeric, $11::integer,"
        " $12::integer, $13::real, $14::numeric, $15, $16::numeric, $17::integer, $18::bigint, $19::integer)",
        {guild, std::to_string(entry.node),
         entry.player_id.empty() ? Parameter{} : Parameter{entry.player_id}, entry.player_name,
         std::to_string(static_cast<int>(entry.operation)), std::to_string(entry.container), std::to_string(entry.slot), item.id,
         std::to_string(item.variant.item_id), std::to_string(item.variant.variation_id), std::to_string(item.quantity),
         item.creation ? Parameter{std::to_string(item.creation->quality)} : Parameter{},
         item.creation ? Parameter{std::to_string(item.creation->durability)} : Parameter{},
         item.creation ? Parameter{std::to_string(item.creation->creation_time)} : Parameter{},
         crate ? Parameter{item.crate->crate_guid} : Parameter{},
         node ? Parameter{std::to_string(item.crate->node_purchased_from)} : Parameter{},
         std::to_string(item.enchantment), std::to_string(entry.at), std::to_string(aoc::guilds::kLedgerCapacity)});
}

}  // namespace aoc::storage::pg
