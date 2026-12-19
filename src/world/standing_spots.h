#pragma once
// Where this server already stands what a plot population places again (docs/plot-actors.md, "Runtime"). One population
// instance record is placed many times -- Aven's End's drop box, 0x5429e6031de6008f, stands at every other node too; a
// guard post or a villager at a dozen posts -- so the instance alone cannot say a row is a duplicate: a row is the
// character, board or box this server stands itself when it is the same instance within kMatchCm of it in x and y.
//
// The rule is this class's alone. StarterNpcCatalog::find (which entry a row stands for), the NPCs the population already
// stands and the starting places' own stations (GameServer::starting_place_station_filter, aoc::net::OwnStations) and the
// boards and drop boxes C5 stands (PlotCommissions::stands) all match by it, so a change of the radius reaches all four.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

namespace aoc::world {

class StandingSpots {
public:
    /// How far a row may stand from a spot of its instance and still be it (the generator's own STANDS_CM,
    /// design generator). x and y only: z is not part of it.
    static constexpr double kMatchCm = 500;

    /// The distance in x and y between two spots, the measure kMatchCm is taken in.
    static double gap_cm(double ax_cm, double ay_cm, double bx_cm, double by_cm) {
        return std::hypot(ax_cm - bx_cm, ay_cm - by_cm);
    }

    /// Records that instance `instance` stands at (x, y).
    void add(uint64_t instance, double x_cm, double y_cm);
    /// Whether a row placing `instance` at (x, y) is one of the spots added: one of that instance within kMatchCm.
    bool stands(uint64_t instance, double x_cm, double y_cm) const;

    bool empty() const { return spots_.empty(); }
    size_t size() const { return spots_.size(); }

private:
    std::multimap<uint64_t, std::pair<double, double>> spots_;
};

}  // namespace aoc::world
