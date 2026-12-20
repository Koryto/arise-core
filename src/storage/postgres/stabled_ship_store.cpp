#include "storage/postgres/stabled_ship_store.h"

#include "world/game_clock.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstdio>
#include <stdexcept>

namespace aoc::storage::pg {

namespace {

/// A double as text Postgres reads back to the same bits.
std::string exact(double value) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", value);
    return text;
}

}  // namespace

std::vector<aoc::world::boats::StabledVehicle> StabledShipStore::load(const std::string& character_id) {
    auto session = database_.session();
    // Migration 165 (sunk_at since 203): item.stabled_ships_of, the character's rows in the order they were bought, in the columns read below.
    const auto rows = session.exec("select * from item.stabled_ships_of($1::text)", {character_id});
    std::vector<aoc::world::boats::StabledVehicle> ships;
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::world::boats::StabledVehicle ship;
        ship.guid = rows.text(row, 0);
        ship.character_id = character_id;
        ship.template_id = rows.identifier(row, 1);
        ship.vehicle_type = static_cast<uint8_t>(rows.unsigned_integer(row, 2));
        ship.home_node = rows.identifier(row, 3);
        const auto state = rows.unsigned_integer(row, 4);
        if (state < 1 || state > 7) throw DatabaseError("A stored ship's state is 1 to 7");
        ship.state = static_cast<aoc::world::boats::CaravanState>(state);
        ship.deed_instance_id = rows.text_or(row, 5, "");
        try {
            ship.components = aoc::world::boats::components_from_json(nlohmann::json::parse(rows.text(row, 6)));
            ship.fish = aoc::world::boats::fish_from_json(nlohmann::json::parse(rows.text(row, 7)));
        } catch (const std::exception& ex) {
            throw DatabaseError("Ship " + ship.guid + " cannot be read: " + ex.what());
        }
        // Kept in Unix seconds (migration 232), held on the synchronized clock (world/game_clock.h); one offset from
        // the purchase, the earliest, so an old ship's times keep their order.
        const double offset = aoc::world::GameClock::unix_offset(rows.real(row, 8));
        ship.created_at = aoc::world::GameClock::from_unix(rows.real(row, 8), offset);
        ship.updated_at = aoc::world::GameClock::from_unix(rows.real(row, 9), offset);
        if (!rows.null(row, 10)) ship.sunk_at = aoc::world::GameClock::from_unix(rows.real(row, 10), offset);
        ships.push_back(std::move(ship));
    }
    return ships;
}

void StabledShipStore::save(const aoc::world::boats::StabledVehicle& ship,
                            const std::function<void(Session&)>& also) {
    auto session = database_.session();
    if (!also) {
        save(session, ship);
        return;
    }
    Transaction transaction(session);
    save(session, ship);
    also(session);
    transaction.commit();
}

void StabledShipStore::save(Session& session, const aoc::world::boats::StabledVehicle& ship) {
    if (ship.guid.size() != 32 || ship.character_id.empty() || !ship.template_id || !ship.home_node)
        throw std::invalid_argument("A ship needs its FGuid, character, template and harbour");
    // Migration 165 (sunk_at since 203): item.stabled_ship_save, the row made or replaced (a guid held by another character is left as it is).
    session.exec(
        "select item.stabled_ship_save($1::text, $2::text, $3::numeric, $4::smallint, $5::numeric, $6::smallint, $7::text, $8::jsonb, $9::jsonb,"
        "                              $10::double precision, $11::double precision, $12::double precision)",
        {ship.guid, ship.character_id, std::to_string(ship.template_id), std::to_string(ship.vehicle_type),
         std::to_string(ship.home_node), std::to_string(static_cast<int>(ship.state)),
         ship.deed_instance_id.empty() ? Parameter() : Parameter(ship.deed_instance_id),
         aoc::world::boats::components_json(ship.components).dump(),
         aoc::world::boats::fish_json(ship.fish).dump(), exact(aoc::world::GameClock::to_unix(ship.created_at)),
         exact(aoc::world::GameClock::to_unix(ship.updated_at)),
         ship.sunk_at ? Parameter(exact(aoc::world::GameClock::to_unix(*ship.sunk_at))) : Parameter()});
}

}  // namespace aoc::storage::pg
