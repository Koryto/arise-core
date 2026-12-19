#pragma once
// player.parked_effects (migration 191): what the last stop left parked, one row a character. Written whole at the stop
// (`player.parked_effects_replace`: the table is deleted and the rows inserted in one statement), taken whole at the start
// and deleted in the same statement (`player.parked_effects_take_all`, with the milliseconds each row has lain, by the database's
// clock), so a row is handed out once: a crash after the start does not restore a consumed buff a second time.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class ParkedEffectsStore {
public:
    struct Row {
        std::string character;
        nlohmann::json payload;
        int64_t away_ms = 0;   // the database's clock: written_at to now
    };

    explicit ParkedEffectsStore(Database& database) : database_(database) {}

    /// Replaces the whole table with `rows` (`{character_id, payload}`).
    void replace(const std::vector<std::pair<std::string, nlohmann::json>>& rows) {
        auto list = nlohmann::json::array();
        for (const auto& [character, payload] : rows) list.push_back({{"character_id", character}, {"payload", payload}});
        auto session = database_.session();
        session.exec("select player.parked_effects_replace($1::jsonb)", {list.dump()});  // migration 191
    }

    /// Every row, deleted by the same statement that returns it.
    std::vector<Row> take_all() {
        auto session = database_.session();
        const auto rows = session.exec("select character_id, payload::text, away_ms from player.parked_effects_take_all()");  // migration 191
        std::vector<Row> out;
        for (int row = 0; row < rows.rows(); ++row)
            out.push_back({rows.text(row, 0), nlohmann::json::parse(rows.text(row, 1)), rows.integer(row, 2)});
        return out;
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
