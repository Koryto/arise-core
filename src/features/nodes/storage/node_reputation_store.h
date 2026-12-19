#pragma once
// A character's reputation with each node (world::NodeReputation, migration 36 node.character_reputation,
// protocol notes "NodeToPlayerReputation"): one row per character and node. Read once per login by
// CharacterPersistence::restore (`load`); written only by a grant, as a statement of the transaction of whatever earned it
// (`add`), which stores a SUM in the database -- two grants never overwrite one another. Header-only, as NodeRoleStore, so
// aoc_character_persistence needs no source of it.
#include "features/nodes/data/node_reputation.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>

namespace aoc::storage::pg {

class NodeReputationStore {
public:
    /// The most reputation a character holds with a node: the top threshold of UAoCRecordConstants::CityNodeReputationToLevel
    /// ([0, 10000, 30000, 60000, 100000], client type layout, record_constants.json). INFERRED: two captures
    /// show a Kal Torhum character at exactly 100000.0 (aoc_tank_caravans pkt 8829, guild_crates_three_with_mule pkt 10385) and
    /// none shows more, but no capture shows a grant stopped at it either.
    static constexpr float kMaxReputation = 100000.0f;

    explicit NodeReputationStore(Database& database) : database_(database) {}

    /// Every row of the character, by node.
    std::map<int64_t, aoc::world::NodeReputation> load(const std::string& character_id) {
        auto session = database_.session();
        std::map<int64_t, aoc::world::NodeReputation> out;
        const auto rows = session.exec(
            "select node_guid, amount, last_decay_time from node.character_reputation where character_id = $1",
            {character_id});
        for (int row = 0; row < rows.rows(); ++row)
            out[static_cast<int64_t>(rows.identifier(row, 0))] = {static_cast<float>(rows.real(row, 1)), rows.integer(row, 2)};
        return out;
    }

    /// Adds `delta` to the character's reputation with `node` inside the caller's transaction, stops at kMaxReputation, and
    /// returns what is stored afterwards. A node the character has no row for starts at `delta` with `now_ticks` as its
    /// LastDecayTime; an existing row keeps its LastDecayTime (every captured grant leaves it alone).
    static aoc::world::NodeReputation add(Session& session, const std::string& character_id, int64_t node, float delta,
                                          int64_t now_ticks) {
        // %.9g round-trips a float, so the column holds exactly what the client is sent.
        char amount[32], cap[32];
        std::snprintf(amount, sizeof(amount), "%.9g", static_cast<double>(delta));
        std::snprintf(cap, sizeof(cap), "%.9g", static_cast<double>(kMaxReputation));
        const auto rows = session.exec(
            "select * from node.reputation_add($1::text, $2::numeric, $3::real, $4::bigint, $5::real)",  // migration 176
            {character_id, std::to_string(static_cast<uint64_t>(node)), amount, std::to_string(now_ticks), cap});
        return {static_cast<float>(rows.real(0, 0)), rows.integer(0, 1)};
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
