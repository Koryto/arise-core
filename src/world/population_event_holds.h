#pragma once
// The world population's slots a world event stands its own creatures on (#1352). Pillars Among Beasts
// (zLegacy_ProgE_RVR_0002_TitansRing_RisenRanks) activates set 0x5429e51976d658e3 at the t361 world spawn group
// RVR_Small_PoI_Minotaur_Titans_Ring_Minos, the group world.json already stands at all times: 36 of the set's 38 entries
// are a world.json slot of the same t230 instance within 0.15 cm (the other two are goblin signs). The event stood its
// 36 minotaurs on top of the world's, and its Active stage has no Timeout, so the Ring's north side stood two of each
// for as long as nobody came. #1071 made a group stand once between two runs; this is the same rule between a run and
// the world (docs/monster-population.md, "A world event on the world's own slots"): while a run's slot stands a
// creature on a world slot, the world slot is held out as a closed gate holds it, and given back when the run's slot
// goes for good (a despawn, a Deactivate, its stage's end) or the run ends; a death whose respawn is queued keeps it.
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

class PopulationEventHolds {
public:
    /// How near an event creature of a slot's own population instance stands to the slot's point to stand on it.
    /// Pillars Among Beasts' 36 stand within 0.15 cm of theirs; no other entry of world-event-sets.json comes within
    /// 1 m of a world.json slot of its instance (test_population_event_holds).
    static constexpr double kSamePointCm = 100.0;

    /// One slot of the population: its point key, a t230 instance it may stand (each alternative's), and its point. A
    /// slot added twice for one instance (its standing creature and the same alternative) is harmless.
    void add_slot(const std::string& slot, uint64_t spawn_record, double x_cm, double y_cm);
    bool indexed() const { return !by_record_.empty(); }
    /// An event creature of `run`'s slot `holder` (its book slot, `wevt-<run>-<slot>`), of instance `spawn_record`,
    /// stands at (x, y): the world slot it stands on, when that is newly held; nothing when it stands on none or is
    /// held already (by this holder's earlier creature, or another run's).
    std::optional<std::string> hold(uint64_t run, const std::string& holder, uint64_t spawn_record, double x_cm,
                                    double y_cm);
    /// The holder's slot went for good: the world slot it held, when no other holder holds it now.
    std::optional<std::string> release_holder(const std::string& holder);
    /// The run ended: the world slots its holders held that no other holder holds, let go.
    std::vector<std::string> release(uint64_t run);
    bool held(const std::string& slot) const { return holders_.count(slot) != 0; }
    size_t held_count() const { return holders_.size(); }
    /// Every holder now (a copy: release while walking it).
    std::vector<std::string> holder_keys() const;

private:
    struct Point {
        std::string slot;
        double x_cm, y_cm;
    };
    struct Holding {
        uint64_t run;
        std::string slot;
    };
    std::unordered_map<uint64_t, std::vector<Point>> by_record_;
    std::map<std::string, Holding> by_holder_;               // holder -> its run and the world slot
    std::map<std::string, std::set<std::string>> holders_;   // world slot -> its holders
};

}  // namespace aoc::world
