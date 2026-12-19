#pragma once
// The heartbeat of playtime (migration 81, docs/accounts.md "Playtime"): the characters that are in the world, told to
// player.playtime_touch, which extends the open play session of each or starts one. The same one-statement shape as
// MayorMessageStore; the database decides what a session is.
#include "storage/postgres/connection.h"

#include <string>
#include <vector>

namespace aoc::storage::pg {

class PlaytimeStore {
public:
    explicit PlaytimeStore(Database& database) : database_(database) {}

    /// Tells the database these characters are in the world now. An id that is not a character is ignored, an empty list does nothing.
    void touch(const std::vector<std::string>& character_ids);

    /// PostgreSQL's text-array literal of the ids: each in double quotes, with backslash and quote escaped.
    static std::string array_literal(const std::vector<std::string>& ids);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
