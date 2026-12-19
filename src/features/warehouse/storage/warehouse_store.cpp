#include "features/warehouse/storage/warehouse_store.h"

// VehicleWriteRefused: the store's own refusal of a write that found the rows other than the caller decided on -- the type CharacterPersistence's one classifier (`nothing_committed`) takes for "nothing was stored".
#include "features/caravans/storage/stabled_vehicle_store.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"

#include <stdexcept>

namespace aoc::storage::pg {

using aoc::items::PostgresInventoryRepository;

namespace {

// node 0 is the character's item chunks, the same at every clerk (WarehouseStore::kGlobalItems); a tab names its node or estate.
void check_container(const std::string& character_id, uint64_t container) {
    if (character_id.empty() || !container)
        throw std::invalid_argument("A warehouse container needs its character and record");
}

// A container's items as the item.warehouse_* functions take them (migration 148): the object item.replace_inventory's p_items holds per item, written by
// the one writer of it (PostgresInventoryRepository::add_json_item, which the inventory save uses).
std::string items_json(uint64_t container, const std::map<uint32_t, aoc::items::ItemInstance>& slots) {
    std::string out = "[";
    for (const auto& [slot, item] : slots) {
        if (item.id.empty()) throw std::invalid_argument("A warehouse item needs its instance id");
        PostgresInventoryRepository::add_json_item(out, container, 0, slot, item, {});
    }
    return out + "]";
}

// `[{"container": record, "items": [...]}, ...]`: what item.warehouse_write_containers takes.
std::string containers_json(const std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>>& containers) {
    std::string out = "[";
    for (const auto& [container, slots] : containers)
        out += (out.size() > 1 ? ",{\"container\":" : "{\"container\":") + std::to_string(container) + ",\"items\":" + items_json(container, slots) + "}";
    return out + "]";
}

}  // namespace

WarehouseHolding WarehouseStore::load(const std::string& character_id, uint64_t node) {
    auto session = database_.session();
    if (node == kGlobalItems) session.exec("select item.warehouse_merge_items($1)", {character_id});
    WarehouseHolding holding;
    const auto items = session.exec("select * from item.warehouse_load($1, $2::numeric)", {character_id, std::to_string(node)});
    for (int row = 0; row < items.rows(); ++row)
        holding.containers[items.identifier(row, 0)].emplace(static_cast<uint32_t>(items.unsigned_integer(row, 1)),
                                                              PostgresInventoryRepository::read_item(items, row, 2));
    const auto unlocks = session.exec("select * from item.warehouse_unlocks_of($1, $2::numeric)", {character_id, std::to_string(node)});
    for (int row = 0; row < unlocks.rows(); ++row) holding.unlocked.push_back(unlocks.identifier(row, 0));
    const auto specialized = session.exec("select * from item.warehouse_specializations_of($1, $2::numeric)", {character_id, std::to_string(node)});
    for (int row = 0; row < specialized.rows(); ++row) holding.specialized[specialized.identifier(row, 0)] = specialized.identifier(row, 1);
    return holding;
}

std::vector<uint64_t> WarehouseStore::nodes_with_holdings(const std::string& character_id) {
    auto session = database_.session();
    const auto rows = session.exec("select * from item.warehouse_nodes($1)", {character_id});
    std::vector<uint64_t> nodes;
    for (int row = 0; row < rows.rows(); ++row) nodes.push_back(rows.identifier(row, 0));
    return nodes;
}

void WarehouseStore::write_container(Session& session, const std::string& character_id, uint64_t node,
                                     uint64_t container, const std::map<uint32_t, aoc::items::ItemInstance>& slots) {
    write_containers(session, character_id, node, {{container, slots}});
}

void WarehouseStore::write_containers(Session& session, const std::string& character_id, uint64_t node,
                                      const std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>>& containers) {
    for (const auto& entry : containers) check_container(character_id, entry.first);
    // One call: the function deletes every container's rows before it inserts any (warehouse_items.instance_id is unique and NOT deferrable, schema.h), so an item that changes container (a move or a swap
    // between two) has left its old row before the new one is inserted.
    session.exec("select item.warehouse_write_containers($1, $2::numeric, $3::jsonb)", {character_id, std::to_string(node), containers_json(containers)});
}

void WarehouseStore::replace_container(Session& session, const std::string& character_id, uint64_t node, uint64_t container,
                                       const std::map<uint32_t, aoc::items::ItemInstance>& expected,
                                       const std::map<uint32_t, aoc::items::ItemInstance>& slots) {
    check_container(character_id, container);
    // item.warehouse_replace_container compares the rows its own delete removed with `expected` by slot, instance and quantity: the container as it IS in this transaction, not as the caller's earlier read saw it.
    // A Claim to Warehouse adds onto a stack in place (the same slot and instance, a larger quantity), so a copy whose quantity is not the row's would write over what another writer added to that stack.
    // A difference raises AR004 (kWarehouseChanged), the store's own refusal.
    try {
        session.exec("select item.warehouse_replace_container($1, $2::numeric, $3::numeric, $4::jsonb, $5::jsonb)",
                     {character_id, std::to_string(node), std::to_string(container), items_json(container, expected), items_json(container, slots)});
    } catch (const DatabaseError& error) {
        if (error.is(kWarehouseChanged)) throw VehicleWriteRefused(error.what());
        throw;
    }
}

void WarehouseStore::save_container(const std::string& character_id, uint64_t node, uint64_t container,
                                    const std::map<uint32_t, aoc::items::ItemInstance>& slots) {
    auto session = database_.session();
    Transaction transaction(session);
    write_container(session, character_id, node, container, slots);
    transaction.commit();
}

bool WarehouseStore::write_unlock(Session& session, const std::string& character_id, uint64_t node, uint64_t record) {
    return session.exec("select item.warehouse_unlock($1, $2::numeric, $3::numeric)", {character_id, std::to_string(node), std::to_string(record)}).boolean(0, 0);
}

bool WarehouseStore::specialize(const std::string& character_id, uint64_t node, uint64_t container, uint64_t record) {
    check_container(character_id, container);
    if (!node || !record) throw std::invalid_argument("A specialization needs its node and record");  // a material tab, never the item chunks' node 0
    // The emptiness test and the write are one statement inside the function, so it is atomic alone. A deposit another process commits after it is not served by the new tab: into a slot beyond the new grid it is an item nothing can reach.
    // ponytail: one game-server process assumed (its own deposits go through the one session that refused the specialization); a per-container pg_advisory_xact_lock in the functions if a second writer ever exists.
    auto session = database_.session();
    return session.exec("select item.warehouse_specialize($1, $2::numeric, $3::numeric, $4::numeric)",
                        {character_id, std::to_string(node), std::to_string(container), std::to_string(record)}).boolean(0, 0);
}

std::optional<int64_t> WarehouseStore::purchase(const std::string& character_id, uint64_t node, uint64_t record,
                                                 uint64_t currency, int64_t copper) {
    auto session = database_.session();
    Transaction transaction(session);
    if (!write_unlock(session, character_id, node, record)) return std::nullopt;  // rolled back: nothing was written
    const int64_t balance = copper > 0 ? WalletStore::adjust(session, character_id, currency, -copper, {MoneyReason::WarehouseUnlock}) : 0;
    transaction.commit();
    return balance;
}

}  // namespace aoc::storage::pg
