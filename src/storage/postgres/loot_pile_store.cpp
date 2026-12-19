// Holds the bodies moved out of loot_pile_store.h.
// The header's own file comment explains the thing.
#include "storage/postgres/loot_pile_store.h"
#include "items/item_instance_json.h"
#include "storage/postgres/commit_gate.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::storage::pg {

namespace {

/// A double as text a `double precision` column reads back to the same bits (std::to_string keeps six decimals, which cuts a socket's position).
std::string exact(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

constexpr const char* kPileArguments = "($1, $2, $3::smallint, $4, $5::boolean, $6::double precision, $7::double precision, $8::double precision, $9::double precision, "
                                       "$10::double precision, $11::jsonb)";

/// The pile at row `row` of `piles` (item.loot_piles_all or loot_pile_find), its items read with `session`.
LootPileRow read_pile(Session& session, const Result& piles, int row) {
    const auto id = piles.text(row, 0);
    const auto items = session.exec("select * from item.loot_pile_items_of($1)", {id});
    std::map<uint32_t, aoc::world::LootPileItem> contents;
    for (int item_row = 0; item_row < items.rows(); ++item_row) {
        aoc::world::LootPileItem item;
        item.variant.item_id = items.identifier(item_row, 2);
        item.variant.variation_id = items.identifier(item_row, 3);
        item.quantity = static_cast<uint32_t>(items.unsigned_integer(item_row, 4));
        // Clamped, not just narrowed: item_definition_catalog.h's
        // `rarity()` throws above INT32_MAX, and a plain
        // `static_cast<uint32_t>` on a 64-bit column would still let a
        // row through that trips that check (`pile_top_rarity`,
        // loot_piles.inl, catches the throw, but a restored row
        // should not need the catch to render at all).
        item.quality = static_cast<uint32_t>(
            std::min<uint64_t>(items.unsigned_integer(item_row, 5), static_cast<uint64_t>(INT32_MAX)));
        item.instance_id = items.text(item_row, 1);
        // The whole item of a player's pile. The quantity column is the count: a partial take rewrites both, but the column is what is read.
        if (!items.null(item_row, 6)) {
            item.instance = aoc::items::item_from_json(nlohmann::json::parse(items.text(item_row, 6)));
            item.instance->quantity = item.quantity;
        }
        contents.emplace(static_cast<uint32_t>(items.unsigned_integer(item_row, 0)), std::move(item));
    }
    const auto kind = piles.integer(row, 6);
    if (kind != static_cast<int64_t>(aoc::world::LootPileKind::Ordinary) &&
        kind != static_cast<int64_t>(aoc::world::LootPileKind::Player))
        throw std::runtime_error("Loot pile " + id + " has a kind this build does not know: " + std::to_string(kind));
    return LootPileRow{id,
                       aoc::world::LootPile(piles.text(row, 1), std::move(contents),
                                            static_cast<aoc::world::LootPileKind>(kind), piles.text(row, 7), piles.boolean(row, 9)),
                       piles.real(row, 2), piles.real(row, 3), piles.real(row, 4), piles.real(row, 8),
                       piles.real(row, 5)};
}

}  // namespace

Parameters loot_pile_parameters(const std::string& id, const aoc::world::LootPile& pile, double x, double y, double z, double yaw, double expiry_seconds) {
    if (id.empty()) throw std::invalid_argument("A loot pile needs an id");
    if (pile.owner_character_id().empty()) throw std::invalid_argument("A loot pile needs an owner");
    auto items = nlohmann::json::array();
    for (const auto& [slot, item] : pile.items()) {
        nlohmann::json row{{"slot", slot}, {"instance_id", item.instance_id}, {"item_id", item.variant.item_id}, {"variation_id", item.variant.variation_id},
                           {"quantity", item.quantity}, {"quality", item.quality}};
        if (item.instance) row["item"] = aoc::items::item_json(*item.instance);
        items.push_back(std::move(row));
    }
    return {id, pile.owner_character_id(), std::to_string(static_cast<int>(pile.kind())), pile.owner_name(), pile.owner_corrupted() ? "true" : "false",
            exact(x), exact(y), exact(z), exact(yaw), std::to_string(expiry_seconds), items.dump()};
}

namespace {
// The commit/read-back gate of a pile's save (audit ECON-02), apart from the other advisory lock users (the inventory's is item.inventory_commit); the lock
// and the try-lock are commit_gate.h's, shared with PostgresInventoryRepository.
std::string pile_commit_key(const std::string& id) {
    return commit_gate_key("item.loot_pile_commit:", id, "A loot pile commit lock needs a pile id");
}
// Takes the gate without waiting (this runs on the game thread, as PostgresInventoryRepository::try_lock_commit does): a gate still held means the save's
// COMMIT is still in flight, and the read-back or delete cannot be trusted, so it throws and the pile is not counted as stored.
void wait_for_pile_commit(Session& session, const std::string& id) {
    if (!try_lock_commit_gate(session, pile_commit_key(id)))
        throw std::runtime_error("the loot pile's save is still committing");
}
}  // namespace

void LootPileStore::save(const std::string& id, const aoc::world::LootPile& pile, double x, double y, double z, double expiry_seconds) {
    // No session means no statement went out: a std::logic_error, which CharacterPersistence::nothing_committed counts as a rollback, so a new pile's save that
    // never reached the database is not read back as one whose answer was lost (audit ECON-02, PlayerPile::save_new_pile).
    auto session = [&] {
        try {
            return database_.session();
        } catch (const std::exception& ex) {
            throw std::logic_error("Loot pile " + id + " was not saved, no database session: " + ex.what());
        }
    }();
    // The function writes the header (an id that has a row has it replaced) and the items in one call; the transaction is the caller's convention, as it was.
    Transaction transaction(session);
    session.exec(std::string("select item.loot_pile_replace") + kPileArguments, loot_pile_parameters(id, pile, x, y, z, 0, expiry_seconds));
    // The gate a read-back after a lost answer waits for (row_after_save): held to the COMMIT, so the row cannot land after that read.
    lock_commit_gate(session, pile_commit_key(id));
    transaction.commit();
}

void LootPileStore::insert_new(Session& session, const std::string& id, const aoc::world::LootPile& pile,
                               double x, double y, double z, double expiry_seconds, double yaw) {
    // The function answers false, and writes nothing, for an id that has a row -- once the transaction that holds it uncommitted has ended, if one does: its insert waits for it on the key.
    const auto made = session.exec(std::string("select item.loot_pile_insert_new") + kPileArguments, loot_pile_parameters(id, pile, x, y, z, yaw, expiry_seconds));
    if (!made.boolean(0, 0)) throw LootPileExists("Loot pile " + id + " is stored already");
}

void LootPileStore::remove_item(Session& session, const std::string& id, uint32_t slot, uint32_t expected_quantity) {
    const auto done = session.exec("select item.loot_pile_item_remove($1, $2::integer, $3::integer)", {id, std::to_string(slot), std::to_string(expected_quantity)});
    if (!done.boolean(0, 0))
        throw LootPileRowsDiffer("Loot pile " + id + " slot " + std::to_string(slot) + " does not hold " + std::to_string(expected_quantity) +
                                 " any more");
}

void LootPileStore::set_item_quantity(Session& session, const std::string& id, uint32_t slot, uint32_t expected_quantity, uint32_t quantity) {
    // The function rewrites the count in the whole item too (jsonb_set of a NULL `item`, a fresh roll, stays NULL).
    const auto done = session.exec("select item.loot_pile_item_set_quantity($1, $2::integer, $3::integer, $4::integer)",
                                   {id, std::to_string(slot), std::to_string(expected_quantity), std::to_string(quantity)});
    if (!done.boolean(0, 0))
        throw LootPileRowsDiffer("Loot pile " + id + " slot " + std::to_string(slot) + " does not hold " + std::to_string(expected_quantity) +
                                 " any more");
}

void LootPileStore::remove(Session& session, const std::string& id) { session.exec("select item.loot_pile_remove($1)", {id}); }

void LootPileStore::remove_player_piles_except(const std::string& character_id, const std::string& keep_id) {
    auto session = database_.session();
    session.exec("select item.loot_piles_remove_player_except($1, $2::smallint, $3)",
                 {character_id, std::to_string(static_cast<int>(aoc::world::LootPileKind::Player)), keep_id});
}

std::vector<LootPileRow> LootPileStore::load() {
    auto session = database_.session();
    session.exec("select item.loot_piles_purge_expired()");
    const auto piles = session.exec("select * from item.loot_piles_all()");
    std::vector<LootPileRow> out;
    out.reserve(static_cast<size_t>(piles.rows()));
    for (int row = 0; row < piles.rows(); ++row) {
        // One pile that cannot be read (an item of it that is not an item any more, a kind this build does not know) is left out and said, where every other pile still comes
        // back: the restart that reads them is not the place to stop for it. A broken connection is not that pile's fault and goes on up.
        try {
            out.push_back(read_pile(session, piles, row));
        } catch (const DatabaseError&) {
            throw;
        } catch (const std::exception& error) {
            spdlog::warn("[LootPile] Pile {} could not be read and is left out: {}", piles.text(row, 0), error.what());
        }
    }
    return out;
}

std::optional<LootPileRow> LootPileStore::find(const std::string& id) {
    auto session = database_.session();
    const auto piles = session.exec("select * from item.loot_pile_find($1)", {id});
    if (piles.rows() == 0) return std::nullopt;
    return read_pile(session, piles, 0);
}

bool LootPileStore::row_after_save(const std::string& id) {
    auto session = database_.session();
    Transaction transaction(session);
    wait_for_pile_commit(session, id);
    const bool found = session.exec("select * from item.loot_pile_find($1)", {id}).rows() > 0;
    transaction.commit();
    return found;
}

void LootPileStore::remove_after_save(const std::string& id) {
    auto session = database_.session();
    Transaction transaction(session);
    wait_for_pile_commit(session, id);
    remove(session, id);
    transaction.commit();
}

}  // namespace aoc::storage::pg
