#pragma once
// The Postgres side of the Destinies (migration 90): quest.character_destinies (one row per character and track) and quest.character_destiny_tasks
// (one per task quest), behind storage/destiny_repository.h. Written through migration 175's functions only (tools/db/roles.sql v_protected); nothing here holds an item
// or money. A save is ONE transaction of two statements (the tracks, the tasks), each a multi-row upsert, however many rows changed. A paid marker
// (character_destiny_tasks.paid, a bit of milestones_paid) only ever goes up in a save, and `save_in` writes the rows in a transaction the caller owns:
// the companion of the inventory save that gives a reward's items (PostgresInventoryRepository::with_companion), so the items and the marker commit
// together.
#include "features/destinies/storage/destiny_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class DestinyStore final : public aoc::destinies::IDestinyRepository {
public:
    explicit DestinyStore(Database& database) : database_(database) {}

    aoc::destinies::StoredDestinies load(const std::string& character_id) override;
    void save(const std::string& character_id, const std::vector<aoc::destinies::DestinyTrackRow>& tracks,
              const std::vector<aoc::destinies::DestinyTaskRow>& tasks) override;

    /// The same two statements in the caller's open transaction (nothing to do for no rows).
    static void save_in(Session& session, const std::string& character_id, const std::vector<aoc::destinies::DestinyTrackRow>& tracks,
                        const std::vector<aoc::destinies::DestinyTaskRow>& tasks);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
