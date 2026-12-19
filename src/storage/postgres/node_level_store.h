#pragma once
// A node's level (protocol notes, idx 26's `current_level`), kept
// across a restart the way character state already is. Same session/
// transaction-free idiom as LevelingStore (character_state_store.h:64-90):
// no store here needs more than one statement, so no Transaction wraps it.
#include "storage/node_level_repository.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>

namespace aoc::storage::pg {

class NodeLevelStore final : public aoc::storage::INodeLevelRepository {
public:
    explicit NodeLevelStore(Database& database) : database_(database) {}

    // guid -> level, every node this database has ever recorded a level for.
    std::map<int64_t, uint8_t> load_all() override;

    void save(int64_t guid, uint8_t level) override;

    // guid -> when its level last changed (the row's updated_at), unix seconds: the mayoral elections' wait after a
    // node reaches Village (features/elections). A read of the existing column; throws when the store cannot answer.
    std::map<int64_t, int64_t> level_times();

private:
    Database& database_;
};
}
