// Holds the bodies moved out of inventory_repository.h: the statement every save runs, and the save of several owners
// in one transaction. The header's own file comment explains the thing.
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/commit_gate.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace aoc::items {

namespace {
// This namespace distinguishes the inventory commit/read-back gate from other advisory lock users.
std::string commit_readback_key(const std::string& owner) {
    return aoc::storage::pg::commit_gate_key("item.inventory_commit:", owner, "An inventory commit lock needs an owner");
}
}  // namespace

void PostgresInventoryRepository::lock_commit(aoc::storage::pg::Session& session, const std::string& owner) {
    aoc::storage::pg::lock_commit_gate(session, commit_readback_key(owner));
}

bool PostgresInventoryRepository::try_lock_commit(aoc::storage::pg::Session& session, const std::string& owner) {
    return aoc::storage::pg::try_lock_commit_gate(session, commit_readback_key(owner));
}

bool PostgresInventoryRepository::resync_after_commit(const std::string& owner) {
    cache_.invalidate(owner);
    auto session = database_.session();
    aoc::storage::pg::Transaction transaction(session);
    if (!try_lock_commit(session, owner)) return false;
    auto stored = load_stored(session, owner);
    transaction.commit();
    if (stored) cache_.put(std::move(*stored));
    return true;
}

// A save that names no reason books 'unspecified' and says so in the log when it moved something the cache can show (wear books nothing, so it
// stays quiet; an owner that is not attached has no baseline to compare with). The site that logs it is the next one to tag.
void PostgresInventoryRepository::warn_if_untagged(const InventorySnapshot& snapshot) const {
    if (reason_) return;
    const auto cached = cache_.get(snapshot.owner_id);
    if (cached && !movements(*cached, snapshot).empty())
        spdlog::warn("[Items] the inventory save of {} moved items under no reason; the ledger books 'unspecified'", snapshot.owner_id);
}

uint64_t PostgresInventoryRepository::replace(const InventorySnapshot& snapshot, std::optional<uint64_t> expected) {
    const auto values = replace_values(snapshot, expected, reason_);
    warn_if_untagged(snapshot);
    auto session = database_.session();
    // Without a companion the one statement is its own transaction.
    if (!companion_) return run_replace(session, values);
    aoc::storage::pg::Transaction transaction(session);
    const auto stored = run_replace(session, values);
    const auto companion = std::move(companion_);
    companion_ = nullptr;
    companion(session);
    transaction.commit();
    return stored;
}

aoc::storage::pg::Parameters PostgresInventoryRepository::replace_values(const InventorySnapshot& snapshot,
                                                                         std::optional<uint64_t> expected,
                                                                         const std::optional<aoc::storage::pg::ItemTag>& tag) {
    if (snapshot.owner_id.empty()) throw std::invalid_argument("An inventory needs an owner");
    // The ledger books movements per instance (migration 84): one instance in two slots has no single movement.
    // Refused here, before anything is written; item.instances' key (23505) refuses it in the database as well.
    require_unique_instances(snapshot);
    return aoc::storage::pg::Parameters{
        snapshot.owner_id,
        expected ? aoc::storage::pg::Parameter(std::to_string(*expected)) : std::nullopt,
        snapshot.class_name, std::to_string(snapshot.backpack_capacity),
        snapshot.starting_equipment_granted ? "true" : "false",
        items_json(snapshot, tag ? tag->from : aoc::storage::pg::Lineage{}),
        std::string(aoc::storage::pg::item_reason_name(tag ? tag->reason : aoc::storage::pg::ItemReason::Unspecified)),
        tag && !tag->actor.empty() ? aoc::storage::pg::Parameter(tag->actor) : std::nullopt};
}

uint64_t PostgresInventoryRepository::run_replace(aoc::storage::pg::Session& session,
                                                  const aoc::storage::pg::Parameters& values) {
    // The function books the item ledger (migration 84) from the rows it replaces, in its own statement: a save
    // stays one statement, and the ledger commits with the inventory or not at all. $7 and $8 are the tag's reason and
    // actor (migration 133's eight-parameter signature).
    return session.exec("select item.replace_inventory($1, $2::bigint, $3, $4::integer, $5::boolean, $6::jsonb, $7, $8)",
                        values).unsigned_integer(0, 0);
}

uint64_t PostgresInventoryRepository::store_staged(aoc::storage::pg::Session& session, const StagedInventory& staged,
                                                   const std::optional<aoc::storage::pg::ItemTag>& tag) {
    if (!staged.loaded_revision) throw std::invalid_argument("A staged inventory is stored against the revision it was derived from");
    return run_replace(session, replace_values(staged.snapshot, staged.loaded_revision, tag));
}

PostgresInventoryRepository::SavedTogether PostgresInventoryRepository::save_together(std::vector<StagedInventory> owners,
                                                                                      const Companion& companion) {
    if (companion_)
        throw std::logic_error("save_together takes its companion as an argument; the pending one would not run");
    // Every writer that locks more than one owner locks them in this order. A trade of A and B and another of B and A
    // would otherwise each hold the header the other waits for.
    std::sort(owners.begin(), owners.end(), [](const StagedInventory& a, const StagedInventory& b) {
        return a.snapshot.owner_id < b.snapshot.owner_id;
    });
    // An owner twice would be saved against a revision its own first save just moved.
    if (std::adjacent_find(owners.begin(), owners.end(), [](const StagedInventory& a, const StagedInventory& b) {
            return a.snapshot.owner_id == b.snapshot.owner_id;
        }) != owners.end())
        throw std::invalid_argument("An inventory is saved once in one save_together");
    // An owner whose carried crate drop has an unknown outcome is not written until it is known (set_write_blocked).
    for (const auto& owner : owners) check_write(owner.snapshot.owner_id);
    // Everything is checked and built before a connection is borrowed, as in `replace`.
    std::vector<aoc::storage::pg::Parameters> calls;
    calls.reserve(owners.size());
    for (const auto& owner : owners) {
        calls.push_back(replace_values(owner.snapshot, owner.loaded_revision, reason_));
        warn_if_untagged(owner.snapshot);
    }

    std::vector<uint64_t> stored(owners.size(), 0);
    try {
        auto session = database_.session();
        aoc::storage::pg::Transaction transaction(session);
        for (size_t i = 0; i < owners.size(); ++i) stored[i] = run_replace(session, calls[i]);
        if (companion) companion(session);
        transaction.commit();
    } catch (const aoc::storage::pg::DatabaseError& error) {
        if (!error.is(aoc::storage::pg::kStaleRevision)) throw;
        // The transaction and the session are gone with the try block, so the reads below run on connections of their
        // own: nothing of this attempt was stored, and an entry that is attached now holds the database's rows.
        for (const auto& owner : owners) resync(owner.snapshot.owner_id);
        return SavedTogether::Stale;
    }
    // Committed: the entries take what was stored, with the revisions the database returned, and not before.
    for (size_t i = 0; i < owners.size(); ++i) {
        InventorySnapshot committed = std::move(owners[i].snapshot);
        committed.revision = stored[i];
        cache_.put(std::move(committed));
    }
    return SavedTogether::Committed;
}

// The ids stay digits in the text (numeric(20,0) holds all 64 bits), so nothing is rounded on the way.
std::string PostgresInventoryRepository::items_json(const InventorySnapshot& snapshot, const aoc::storage::pg::Lineage& from) {
    std::string out = "[";
    for (const auto& [slot, item] : snapshot.backpack) add_json_item(out, kBackpack, 0, slot, item, from);
    for (const auto& [slot, item] : snapshot.equipment)
        add_json_item(out, kEquipment, 0, static_cast<uint32_t>(slot), item, from);
    for (const auto& [bag, entries] : snapshot.resource_bags)
        for (const auto& [slot, item] : entries)
            add_json_item(out, kResourceBag, static_cast<uint32_t>(bag), slot, item, from);
    for (const auto& [slot, item] : snapshot.quest) add_json_item(out, kQuest, 0, slot, item, from);
    return out + "]";
}

void PostgresInventoryRepository::add_json_item(std::string& out, uint64_t container, uint64_t bag_slot, uint32_t slot,
                                                const ItemInstance& item, const aoc::storage::pg::Lineage& from) {
    if (item.creation) item.creation->validate();
    const bool crate = item.crate && !item.crate->crate_guid.empty();
    const bool node = item.crate && item.crate->node_purchased_from;
    const auto text = [](const std::string& value) {
        std::string quoted = "\"";
        for (const char c : value) {
            if (c == '"' || c == '\\') quoted += '\\';
            if (static_cast<unsigned char>(c) < 0x20) {
                char escape[8];
                std::snprintf(escape, sizeof escape, "\\u%04x", static_cast<unsigned>(c));
                quoted += escape;
            } else {
                quoted += c;
            }
        }
        return quoted + "\"";
    };
    char durability[40];
    std::snprintf(durability, sizeof durability, "%.9g", item.creation ? static_cast<double>(item.creation->durability) : 0.0);
    // The instance this one was made from, for the ledger's row where it appears (migration 133); the function drops it on a row that did not appear.
    const auto origin = from.find(item.id);
    out += out.size() > 1 ? ",{" : "{";
    out += "\"container\":" + std::to_string(container) + ",\"bag_slot\":" + std::to_string(bag_slot) +
           ",\"slot\":" + std::to_string(slot) + ",\"instance_id\":" + text(item.id) +
           ",\"item_id\":" + std::to_string(item.variant.item_id) +
           ",\"variation_id\":" + std::to_string(item.variant.variation_id) +
           ",\"quantity\":" + std::to_string(item.quantity) +
           ",\"quality\":" + (item.creation ? std::to_string(item.creation->quality) : "null") +
           ",\"durability\":" + (item.creation ? durability : "null") +
           ",\"creation_time\":" + (item.creation ? std::to_string(item.creation->creation_time) : "null") +
           ",\"crate_guid\":" + (crate ? text(item.crate->crate_guid) : "null") +
           ",\"node_purchased_from\":" + (node ? std::to_string(item.crate->node_purchased_from) : "null") +
           // A sport-fishing crate's FishLength and FishWeight, "6=58.534733;7=7.179314" (migration 59's
           // item.replace_inventory stores it; null for every other item).
           ",\"custom_data\":" + (item.custom_data.empty() ? std::string("null") : text(custom_data_text(item.custom_data))) +
           ",\"enchantment\":" + std::to_string(item.enchantment) +
           (origin != from.end() ? ",\"from_instance\":" + text(origin->second) : std::string()) + "}";
}

}  // namespace aoc::items
