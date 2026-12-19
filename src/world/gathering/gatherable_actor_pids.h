#pragma once
// PlayerInteractDefinition ids (the "PID" a GatherableActor's
// InteractableComponent replicates at h14 inner h6, docs/gathering-wire.md
// "The IC block, decoded") for every GatherableActorDef that has one --
// design/gatherable-actor-pids.json, 339 of the 454 defs, exported from the
// client's own records (design generator export-pids; the six
// pairs first read off captures are its check). A def id with no entry here
// has no interaction in the client's data, so none can open on the wire --
// DesignLibrary logs that gap once, at load (src/net/design_library.h).
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

// One row of design/gatherable-actor-pids.json's own "defs" object: the
// label is that object's own key -- the def's record name, suffixed _2, _3
// where a name repeats ("Rarity"), or for the six capture-checked defs the
// short name docs/gathering-wire.md's own table uses ("willow", ...) -- so a
// caller (the `!gatherable` GM command, src/net/gathering/gatherable_actors.h) can
// name every def uniquely.
struct GatherableActorPidEntry {
    std::string label;
    uint64_t gatherable_actor_def_id = 0;
    uint64_t player_interaction_def_id = 0;
};

class GatherableActorPidCatalog {
public:
    static GatherableActorPidCatalog load(const std::filesystem::path& path);

    size_t size() const { return entries_.size(); }
    const std::vector<GatherableActorPidEntry>& entries() const { return entries_; }

    /// The wire PID for a GatherableActorDef id, or nullptr when the def has
    /// no interaction in the client's data.
    const uint64_t* find(uint64_t gatherable_actor_def_id) const;

private:
    std::vector<GatherableActorPidEntry> entries_;
};

} // namespace aoc::world
