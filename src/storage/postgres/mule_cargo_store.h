#pragma once
// A crate mule's cargo (docs/trading.md 4.6, section 6; migration 41):
// the crate in each of its two saddle bags, by the mule's item record, so a
// relog finds it there, and -- with `mule_despawn_drops_crates` off -- a
// dismissed mule brings its load back at the next summon (items/mule_cargo.h;
// on, a despawning mule's crates go on the ground and its bags are saved
// empty, world/mule_cargo_drop.h).
//
// One row per loaded bag. The item columns are inventory_items' own, in the
// same order and with the same rules as PostgresInventoryRepository's
// read_item/add_json_item: the creation state all or nothing, the crate's origin
// (migration 40's crate_guid and node_purchased_from) either or both.
//
// The store names no table (migration 153): it reads with item.mule_cargo_of and writes with item.mule_cargo_replace, which take the bags in the shape
// item.replace_inventory's p_items has (a bag's number in `slot`).
#include "items/mule_cargo.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/inventory_repository.h"

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

class MuleCargoStore {
public:
    explicit MuleCargoStore(Database& database) : database_(database) {}

    aoc::items::MuleCargoHold load(const std::string& character_id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from item.mule_cargo_of($1)", {character_id});
        aoc::items::MuleCargoHold hold;
        for (int row = 0; row < rows.rows(); ++row) {
            const auto bag = rows.unsigned_integer(row, 1);
            if (bag >= aoc::items::MuleCargo::kBags) throw DatabaseError("A mule has two saddle bags");
            hold[rows.identifier(row, 0)].bags[bag] = read_item(rows, row);
        }
        return hold;
    }

    /// One mule's bags as they are now: its rows replaced whole, in one
    /// transaction, so a failed save leaves the bags as they were stored.
    /// `also`, when given, runs in that same transaction after the rows are
    /// written (the way StabledVehicleStore::save_crates takes its companion):
    /// a despawning mule's crates become rows of item.ground_crates in the
    /// commit that empties their bags (#646), so each is in its bag or on the
    /// ground, never both, never neither. A throw from `also` rolls the rows back.
    void save(const std::string& character_id, uint64_t mount_item_id, const aoc::items::MuleCargo& cargo,
              const std::function<void(Session&)>& also = {}) {
        auto session = database_.session();
        Transaction transaction(session);
        write(session, character_id, mount_item_id, cargo);
        if (also) also(session);
        transaction.commit();
    }

    /// The same rows in the caller's open transaction: PostgresInventoryRepository::with_companion hands the inventory
    /// save's session over, so a crate loaded into a bag (or taken out) moves between inventory_items and mule_cargo
    /// in ONE transaction -- item.instances (migration 31) refuses an id in both tables at COMMIT.
    static void write(Session& session, const std::string& character_id, uint64_t mount_item_id,
                      const aoc::items::MuleCargo& cargo) {
        if (character_id.empty() || !mount_item_id) throw std::invalid_argument("Mule cargo needs its character and mule");
        // The function deletes the mule's rows and inserts these in one call, in the caller's transaction; a mule with no bags loaded is its rows deleted.
        std::string bags = "[";
        for (size_t bag = 0; bag < cargo.bags.size(); ++bag) {
            if (!cargo.bags[bag]) continue;
            if (cargo.bags[bag]->id.empty()) throw std::invalid_argument("A crate in a saddle bag needs its instance id");
            aoc::items::PostgresInventoryRepository::add_json_item(bags, 0, 0, static_cast<uint32_t>(bag), *cargo.bags[bag], {});
        }
        session.exec("select item.mule_cargo_replace($1, $2::numeric, $3::jsonb)", {character_id, std::to_string(mount_item_id), bags + "]"});
    }

private:
    static aoc::items::ItemInstance read_item(const Result& rows, int row) {
        aoc::items::ItemInstance item{rows.text(row, 2), {rows.identifier(row, 3), rows.identifier(row, 4)},
                                      std::nullopt, static_cast<uint32_t>(rows.unsigned_integer(row, 5))};
        if (!item.quantity) throw std::invalid_argument("Invalid stack quantity");
        if (!rows.null(row, 6)) {
            item.creation = aoc::items::ItemCreationState{static_cast<uint32_t>(rows.unsigned_integer(row, 6)),
                                                          static_cast<float>(rows.real(row, 7)), rows.identifier(row, 8)};
            item.creation->validate();
        }
        const bool crate = !rows.null(row, 9) && !rows.text(row, 9).empty();
        const bool node = !rows.null(row, 10);
        if (crate || node)
            item.crate = aoc::items::CrateOrigin{crate ? rows.text(row, 9) : "", node ? rows.identifier(row, 10) : 0};
        // A sport-fishing crate's FishLength and FishWeight (migration 56).
        if (!rows.null(row, 11)) item.custom_data = aoc::items::custom_data_of(rows.text(row, 11));
        const auto level = rows.integer(row, 12);
        if (level < 0) throw std::invalid_argument("Invalid enchantment level");
        item.enchantment = static_cast<uint32_t>(level);
        return item;
    }

    Database& database_;
};

}  // namespace aoc::storage::pg
