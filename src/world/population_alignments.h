#pragma once
// The alignments a creature's spawn gives it on top of its class's:
// design/population-alignment-overrides.json, written by
// design generator from the retail design-data
// export's PopulationInstance records.
//
// A creature's faction is the alignments it holds (world/relationships.h).
// Its Blueprint's `StartingAlignments` were all this server gave it. Retail's
// spawn path (client protocol-ref) first adds the instance record's
// `AlignmentOverridesIds` (FPopulationInstanceRecordBase +0x498) to the
// actor's alignment container, each tagged with the spawner's guid or, when
// `bAlignmentOverridesApplyWithoutGuids` (+0x4a8) is set, the all-zero guid,
// and then adds the class's `StartingAlignments` unconditionally. So a spawn's
// override is added, never a replacement, and it is walked first.
//
// Keyed by the instance guid, a placement's `spawn_record`, so every
// placement and every respawn alternative of the record gets it whatever
// population file it stands in. `apply` stores the ids as the placement's
// `spawn_alignments`, which `NpcCombatWorld::add` hands its combatant and
// `spawn_side` (world/relationships.h) puts ahead of the class's.
//
// The guid tag is kept (`spawn_alignments_without_guids`) but no resolution
// this server runs reads it: an override meets as a class alignment does
// (`RelationshipCatalog::meets` without instances). Only the actor-aware
// Cleric resolution supplies instances, and that path is left as it is.
#include "world/monster_population.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

struct SpawnAlignmentRecord {
    std::vector<uint64_t> alignments;   // CharacterAlignment guids, in the record's order
    bool without_guids = false;         // bAlignmentOverridesApplyWithoutGuids
};

class PopulationAlignments {
public:
    /// Reads `path`; never throws. A missing or malformed file is empty and
    /// says why in `problem()`; an entry that does not keep to the file's
    /// contract is left out and counted there.
    static PopulationAlignments load(const std::filesystem::path& path);

    /// The overrides of instance record `spawn_record`, or null.
    const SpawnAlignmentRecord* find(uint64_t spawn_record) const;
    size_t size() const { return instances_.size(); }
    bool empty() const { return instances_.empty(); }
    const std::string& problem() const { return problem_; }

    /// Sets (or clears) one placement's `spawn_alignments` from its
    /// `spawn_record`; whether the file names that record.
    bool apply(NpcPlacement& placement) const;

    struct Applied {
        size_t placements = 0;       // placements given a spawn's alignments
        size_t alternatives = 0;     // respawn alternatives given them
        size_t without_guids = 0;    // of `placements`, those applied without guids
    };
    /// The same for every placement of `population` and every alternative a
    /// respawn can draw.
    Applied apply(MonsterPopulation& population) const;

    /// For a test: a file of these records, as `load` would read it.
    static PopulationAlignments of(std::unordered_map<uint64_t, SpawnAlignmentRecord> instances) {
        PopulationAlignments out;
        out.instances_ = std::move(instances);
        return out;
    }

private:
    std::unordered_map<uint64_t, SpawnAlignmentRecord> instances_;
    std::string problem_;
};

} // namespace aoc::world
