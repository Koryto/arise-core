#pragma once
// Stage 2 of rare gatherable spawns, layer L7: the spawns and their timers
// survive a restart (docs/persistence.md, docs/gathering-wire.md "Stage 2:
// the spawn worker"). One row per (spawner, rarity) row's own timer and
// last-rolled quota, one row per still-known placement -- the same "domain
// object in, one transaction per write" shape loot_pile_store.h already
// uses. `GatherableSpawnService` (net/gathering/gatherable_spawns.cpp) is
// the only caller: it builds every record below from its own worker-thread-
// confined state and calls `load`/`apply` from that same thread, on its own
// `Database` (never GameServer's shared one, so a boot-sized save never
// competes with the lobby/character-save path for the same handful of
// connections) -- never handing a Session/Connection to any other thread.
//
// Every timer here is the same absolute wall-clock seconds
// (GameServer::synchronized_seconds, aoc::world::GameClock: Unix time less its epoch, migration 19) every other
// gathering timer already runs on, stored as `timestamptz` via
// `to_timestamp()`/`extract(epoch from ...)` -- a restart resumes with the
// real remaining time by reading the same clock again, never a steady-
// clock-relative countdown re-armed from scratch (unlike LootPileRow's own
// `remaining_seconds`, which is exactly that because a ground pile's expiry
// is otherwise timed off `std::chrono::steady_clock`).
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

// One (spawner, rarity) row's own persisted timer and last-rolled quota
// (GatherableSpawnService::RowTimer plus GatherableSpawner::quota_of --
// always written and restored together, so one record holds both).
struct GatherableSpawnRowRecord {
    uint64_t spawner_id = 0;  // GatherableSpawnerDef::id -- the design record's own guid
    uint8_t rarity = 0;
    int32_t quota = 0;
    double due_at_epoch_s = 0;
    // The kind's fill (DynamicGatheringKind::fill, 1 for a spawner under no band) the quota was rolled or last derived
    // under; 0 = not saved (a row written before migration 196). A restore whose fill differs rolls the row again.
    double fill = 0;
};

// One still-known placement: everything GatherableSpawnService::restore
// needs to put it back into its own spawner's standing set, the shared
// occupancy set, placements_/placement_id_of_ and (if harvested) the
// pending removal/replacement queues, without a second lookup anywhere but
// the current run's own GatherableSpawnIndex. `foliage_name`/`foliage_number`/
// `uuid_name`/`uuid_number`/`instance_key` are the placement's own
// GatherableComponentRef + key (world/gathering/gatherable_spawn_index.h)
// rather than its raw instance id, which a rebuilt index is free to
// renumber across a restart.
struct GatherableSpawnPlacementRecord {
    uint64_t placement_id = 0;
    uint64_t spawner_id = 0;
    uint8_t rarity = 0;
    uint64_t def_id = 0;
    std::string foliage_name;
    int32_t foliage_number = 0;
    std::string uuid_name;
    int32_t uuid_number = 0;
    int32_t instance_key = 0;
    bool harvested = false;
    std::optional<double> remove_at_epoch_s;   // set only while harvested and a removal is pending
    std::optional<double> replace_at_epoch_s;  // set only while harvested and a replacement is pending
};

// Everything `load()` hands back in one call, for GatherableSpawnService's
// own restore-vs-boot decision: both empty means a fresh database, or a
// world never booted before -- read as "boot from scratch", never as
// "restore an empty world".
struct GatherableSpawnSnapshot {
    std::vector<GatherableSpawnRowRecord> rows;
    std::vector<GatherableSpawnPlacementRecord> placements;
};

// One worker step's own writes, batched into the one transaction `apply`
// below commits or not at all. GatherableSpawnService only calls `apply`
// when at least one vector is not empty (a report_harvest, a reject, a row
// re-roll or a scheduled removal/replacement always touches one), but
// `apply` itself checks again so a caller never has to.
struct GatherableSpawnChanges {
    std::vector<GatherableSpawnPlacementRecord> added;  // a fresh placement -- insert
    std::vector<uint64_t> removed;                       // a placement gone (removed or rejected) -- delete by id
    // A harvest report only ever changes these three columns on an
    // already-inserted row -- never the def/rarity/position it was
    // inserted with, which stay fixed for a placement's whole life.
    struct HarvestUpdate {
        uint64_t placement_id = 0;
        bool harvested = false;
        std::optional<double> remove_at_epoch_s;
        std::optional<double> replace_at_epoch_s;
    };
    std::vector<HarvestUpdate> harvested;
    std::vector<GatherableSpawnRowRecord> rows;  // upsert, keyed (spawner_id, rarity)
    // A row whose spawner this run no longer runs (static rarity is dead since retail 0.18, docs/gathering-wire.md
    // "Rares as foliage") -- delete, keyed (spawner_id, rarity). Only spawner_id and rarity are read.
    std::vector<GatherableSpawnRowRecord> removed_rows;
};

class IGatherableSpawnStore {
public:
    virtual ~IGatherableSpawnStore() = default;
    virtual GatherableSpawnSnapshot load() = 0;
    virtual void apply(const GatherableSpawnChanges& changes) = 0;
};

class GatherableSpawnStore final : public IGatherableSpawnStore {
public:
    explicit GatherableSpawnStore(Database& database) : database_(database) {}

    // Startup: every row currently in gatherable_spawn_rows/gatherable_spawns.
    GatherableSpawnSnapshot load() override;

    // One worker step's own writes, one transaction: every insert, delete,
    // update and upsert together or not at all.
    void apply(const GatherableSpawnChanges& changes) override;

private:
    Database& database_;
};
}  // namespace aoc::storage::pg
