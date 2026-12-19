#pragma once
// A population point's pending respawn, kept across a restart (migration 124,
// world.population_respawns; docs/monster-population.md "Long respawns").
//
// PopulationSlots (world/population_slots.h) keeps a waiting point on the
// steady clock, which a restart loses: every point stands up again at load.
// For a point whose respawn is minutes that is close enough to retail. For
// one whose respawn is days -- Tumok the Wretched, 255600-262800 s from his
// death (PopulationInstance WorldBoss_CyclopsShaman_Tumok_the_Wretched,
// RespawnTime 259200, RespawnVariance 3600) -- it would make a restart the
// boss's respawn. So GameServer writes such a point's wall-clock respawn here
// at its death, reads the table at load to keep it waiting, and deletes the
// row when its successor stands.
#include "storage/postgres/connection.h"

#include <string>
#include <vector>

namespace aoc::storage::pg {

struct PopulationRespawnRecord {
    std::string slot;            // NpcPlacement::spawn_slot
    double died_at_epoch_s = 0;
    double respawn_at_epoch_s = 0;
};

class PopulationRespawnStore final {
public:
    explicit PopulationRespawnStore(Database& database) : database_(database) {}
    std::vector<PopulationRespawnRecord> load();
    void save(const PopulationRespawnRecord& record);
    void forget(const std::string& slot);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
