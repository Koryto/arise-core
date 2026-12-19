#pragma once
// A character's certification per profession: the tier it holds above Novice, one row each in
// player.character_certifications (schema.h migration 85). No row means the starting tier (Novice), so a demotion
// to Novice deletes the row.
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <string>

namespace aoc::storage::pg {

class CertificationStore {
public:
    explicit CertificationStore(Database& database) : database_(database) {}

    /// leveling type -> certification guid, every row of the character.
    std::map<uint64_t, uint64_t> load(const std::string& character_id) {
        auto session = database_.session();
        const auto rows = session.exec(
            "select leveling_type, certification from player.character_certifications where character_id = $1",
            {character_id});
        std::map<uint64_t, uint64_t> out;
        for (int row = 0; row < rows.rows(); ++row)
            out[static_cast<uint64_t>(rows.integer(row, 0))] = static_cast<uint64_t>(rows.integer(row, 1));
        return out;
    }

    /// Whether `certification` is kept as a row: the starting tier (`starting`, the Novice guid) and 0 are not -- no row
    /// is Novice, so a demotion to Novice deletes the row instead of writing one.
    static bool stores_row(uint64_t certification, uint64_t starting) {
        return certification != 0 && certification != starting;
    }

    /// Throws DatabaseError on a failed write.
    void set(const std::string& character_id, uint64_t leveling_type, uint64_t certification) {
        database_.session().exec(
            "select player.certification_set($1::text, $2::bigint, $3::bigint)",  // migration 179
            {character_id, std::to_string(static_cast<int64_t>(leveling_type)),
             std::to_string(static_cast<int64_t>(certification))});
    }
    void clear(const std::string& character_id, uint64_t leveling_type) {
        database_.session().exec(
            "select player.certification_clear($1::text, $2::bigint)",  // migration 179
            {character_id, std::to_string(static_cast<int64_t>(leveling_type))});
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
