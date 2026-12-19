#pragma once
// What the Destinies keep in the database (migration 90, quest.character_destinies and quest.character_destiny_tasks), as rows with no SQL in them:
// the service reads a character's rows once, holds them, and writes the ones that changed in one go. The Postgres store is destiny_store.h; the tests
// use a store in memory.
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::destinies {

/// One track of one character. The GUIDs are FGuids as 32 lowercase hex digits; times are the synchronized clock's seconds.
struct DestinyTrackRow {
    uint64_t track_quest = 0;              // the ROOT quest's id: what the window names a track by
    std::string instance;                  // the track quest's InstanceGuid (221's DestinyTrackInstanceGuid)
    bool blacklisted = true;
    double started_at = 0;
    int32_t reward = 0;                    // Destiny_Reward
    std::vector<double> milestone_at;      // per milestone in the catalog's order: when reached, -1 not yet
    int32_t milestones_paid = 0;           // a bit per milestone, set in the transaction that gave its reward
};

/// One task quest of one character.
struct DestinyTaskRow {
    uint64_t task_quest = 0;
    std::string instance;
    std::vector<int32_t> counts;           // per leaf objective in the catalog's order
    uint32_t done_mask = 0;
    double completed_at = -1;              // -1: running
    bool paid = false;                     // its reward was given (in the transaction that stored this)
};

struct StoredDestinies {
    std::vector<DestinyTrackRow> tracks;
    std::vector<DestinyTaskRow> tasks;
    bool empty() const { return tracks.empty() && tasks.empty(); }
};

class IDestinyRepository {
public:
    virtual ~IDestinyRepository() = default;
    /// Everything stored for a character; empty for one that has none. Throws when the store cannot be read.
    virtual StoredDestinies load(const std::string& character_id) = 0;
    /// Inserts or updates the given rows, all or none. Throws when they could not be written.
    virtual void save(const std::string& character_id, const std::vector<DestinyTrackRow>& tracks, const std::vector<DestinyTaskRow>& tasks) = 0;
};

}  // namespace aoc::destinies
