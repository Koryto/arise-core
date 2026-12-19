#pragma once
// How a planted record grows: which foliage state it stands in at a given time, and when that changes next. A planted record starts
// in its foliage record's MinState and grows to its MaxState, each state lasting its state record's LifecycleDuration; at MaxState it
// stays, whatever lifecycle that state's record carries (Plant_GraveLily's and Plant_FungalAnemone's Adult have 7200 s and stay
// Adult). So growth is a function of the time since planting alone, and a logout, a relog or a restart changes nothing: the caller
// keeps `planted_at` with the plant (docs/freeholds.md, "Planting", "How a plant grows" and "Rarity"). The one rule at the other end of a
// plant's life is here too: how long the node of a harvested plant lasts (`lifespan_after_harvest`). Values and arithmetic only: no
// network, no database, no state.
//
// The times are seconds on one clock, whichever the caller keeps `planted_at` on (the synchronized clock, aoc::world::GameClock:
// `now` and `planted_at` are only subtracted).
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {
class GatheringCatalog;
}

namespace aoc::freeholds {

struct FreeholdPlantable;

/// One state a plant passes through.
struct GrowthStage {
    uint32_t state = 0;  // EFoliageState: 0 Infancy, 1 Juvenile, 2 Adult (client type layout)
    double seconds = 0;  // how long the plant stays in it: the state record's LifecycleDuration; not read for the last stage
};

/// The states of one plant from MinState to MaxState, in order. The last is where the plant stays.
struct GrowthTimeline {
    std::vector<GrowthStage> stages;
};

class PlantGrowth {
public:
    /// The timeline of `plant` from the gathering records: its GatherableActorDef names a foliage record, whose `states` name a state
    /// record for each state from MinState to MaxState, and the record's `lifecycle_duration` is the time in that state. Crops name
    /// the same record for Infancy and for Juvenile, so the two stages are equal. Empty when the
    /// data has no way to time it: the actor definition, its foliage record or a state's record is missing, a state is missing from
    /// the foliage record, or a state before the last has no lifecycle above zero (the plant would never leave it, or leave it at
    /// once, and nothing says which). It uses `gathering`'s inline accessors only.
    static std::optional<GrowthTimeline> timeline_of(const FreeholdPlantable& plant, const aoc::world::GatheringCatalog& gathering);

    /// The state a plant planted at `planted_at` stands in at `now`. The first stage until its first boundary, a stage's end being
    /// the boundary at which the next one starts (a plant exactly 7200 s old is Juvenile); the last stage from its start on. A `now`
    /// before `planted_at` (or a time that is not a number) gives the first stage. Throws std::invalid_argument for a timeline with no
    /// stage.
    static uint32_t stage_at(const GrowthTimeline& timeline, double planted_at, double now);

    /// When the plant changes state next after `now`, on the clock `planted_at` is on: the end of the stage it stands in at `now`.
    /// Empty once it stands in the last stage, which does not end. At a boundary itself the stage has changed, so the answer is the
    /// following boundary. Throws std::invalid_argument for a timeline with no stage.
    static std::optional<double> next_change_at(const GrowthTimeline& timeline, double planted_at, double now);

    /// The least seconds a harvested node lasts. AGatherableActor's virtual at vtable slot 0x830 gives a gathered node that does not respawn
    /// SetLifeSpan(max(MeshLifetimeDuration, 3.0)) (protocol notes), and a placed node always is one that does not
    /// respawn: its slot 0x830 sets bRespawn (+0x488) to 0 before it calls that one (protocol notes).
    static constexpr double kMinLifespanSeconds = 3.0;

    /// How many seconds the node of a harvested `plant` lasts before it is despawned: the plant's `mesh_lifetime_s` (the MeshLifetimeDuration
    /// of the state record the retail node reads, which freehold_plant_catalog.h keeps beside the record), and never less than
    /// kMinLifespanSeconds. A record with none (0), one below the floor and a value that is not a number all give the floor. Nothing else
    /// of `plant` is read.
    static double lifespan_after_harvest(const FreeholdPlantable& plant);
};

}  // namespace aoc::freeholds
