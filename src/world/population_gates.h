#pragma once
// Which population points retail gates, and whether each stands right now.
//
// worldSpawns.json, the source of config/monsters/populations/world.json, dropped
// every gating field, so each imported point stood around the clock and at every
// node level (docs/re/event-spawn-conditions.md). The client's own design data
// has the gates: a population instance, its set or its world spawn group names a
// FilteringOverrideRecord -- one PopulationFilters of time of day, node ids, zone
// ids, a node level range, cultures, node types, biomes, seasons, weather and
// required tags (client type layout "FPopulationFilters").
// design generator reads them offline and writes
// design/population-gates.json: per gated row of the population files, its filter.
//
// What is modelled here: the time window (TimeOfDayStart/End, hours; 20 -> 5
// wraps midnight, the same rule as the client's IsDailyTimeInRange that MR !140's
// world clock follows) and the node level range against the nodes the filter
// names, directly (NodeIds) or through a zone (ZoneOfInfluenceIds -> design/
// zois.json city_node_id), and the Seasons list against the world season
// (world/season.h, docs/seasons.md). Cultures, node types, biomes, weather and
// required tags have no model on this server yet and let a row stand; `unmodelled`
// counts them so the log can say so (docs/population-gates.md).
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "world/season.h"

namespace aoc::world {

struct PopulationFilter {
    std::string name;
    std::optional<std::pair<int, int>> time_of_day;   // [start, end) hours, wrapping when start > end
    std::vector<int64_t> nodes;                        // NodeIds plus the nodes of ZoneOfInfluenceIds
    int node_level_min = 0, node_level_max = 6;        // ENodeLevel Wilderness..Metropolis
    bool other_conditions = false;                     // cultures/node types/biomes/weather/tags: unmodelled
    // FPopulationFilters.Seasons (client type layout) as a bitmask of 1 << Season; 0 is an empty list,
    // which passes (protocol-ref, docs/seasons.md "Population filters").
    uint8_t seasons = 0;
    // The level a named node is judged at while this server has none for it ("unknown_level" in the file). Unset --
    // design/population-gates.json -- such a node lets the row stand. The node layouts' gates
    // (design/node-layout-gates.json) set 0: a town's people stand no sooner than its buildings, which
    // NodeLayoutReplicators stands at Wilderness until the store has answered.
    std::optional<int> unknown_level;
};

/// One alternative of a population slot (several instances share a point and retail draws one of them).
struct SlotAlternative {
    double chance = 0;    // retail's percent
    bool gated = false;   // it has a filter of its own: FilteringOverrideRecord on its instance, set or group
    bool open = true;     // that filter is open now
};

struct SlotVerdict {
    enum class Kind { Keep, Hold, Redraw } kind = Kind::Keep;
    size_t index = 0;   // Redraw: the alternative the creature becomes
};

/// What a standing (or respawning) creature of a slot does when the gates change -- OUR reading, the sources do not
/// decide it (docs/population-gates.md): a creature's drawn alternative stays its own. Open, it is kept; closed, it is
/// held, as the gate says -- except that it is redrawn when another alternative of the slot is open and itself gated, so
/// a day pack at dusk becomes the slot's night pack and back at dawn (never an ungated one: that would take a night
/// creature off its slot for good, nothing ever redraws toward it). The redraw picks among the open gated
/// alternatives by their retail chances over that subset. `roll` is a uniform number in [0, 1).
SlotVerdict judge_slot(const std::vector<SlotAlternative>& alternatives, bool current_open, double roll);

class PopulationGates {
public:
    /// `gates`: design/population-gates.json; `zois`: design/zois.json (ZOIRecord.city_node_id). A missing or
    /// unreadable file gates nothing.
    static PopulationGates load(const std::filesystem::path& gates, const std::filesystem::path& zois);

    struct World {
        double hour = 12.0;                                   // the hour of day, [0, 24)
        const std::map<int64_t, uint8_t>* node_levels = nullptr;   // node guid -> ENodeLevel; a node not in it is unknown
        std::optional<Season> season;                         // the world season; unset lets a Seasons filter pass
    };

    /// The filter a population row (`population:<group>:<index>`) is under, or nullptr: ungated.
    const PopulationFilter* filter_of(const std::string& row_id) const;
    /// Whether the row stands under `world`. Ungated rows stand; an unknown node's level lets a row stand.
    bool open(const std::string& row_id, const World& world) const;
    bool open(const PopulationFilter& filter, const World& world) const;
    /// A slot's alternatives as the slot rule (`judge_slot`) reads them under `world`: each one's retail chance, whether
    /// it carries a gate at all, and whether that gate is open.
    std::vector<SlotAlternative> describe_slot(const std::vector<std::string>& row_ids, const std::vector<double>& chances,
                                               const World& world) const;
    /// [start, end) in hours, wrapping past midnight when start > end.
    static bool hour_in(double hour, int start, int end);

    size_t gated() const { return rows_.size(); }
    /// Whether the row has a filter of its own: a row without one stands whatever the hour, season and node levels.
    bool gates(const std::string& row_id) const { return rows_.count(row_id) > 0; }
    size_t filters() const { return filters_.size(); }
    struct Unmodelled { size_t rows_with_other_conditions = 0, rows_with_nodeless_level_range = 0; };
    Unmodelled unmodelled() const;

    /// Takes in a second file's gates: design/node-layout-gates.json, the node layouts' own rows
    /// (design generator), beside design/population-gates.json. A row this file already gates
    /// keeps its gate, and a row of `other` whose filter id this file already uses for another filter is left out
    /// (the layout file's ids are 0xFFE0..., population_gates.py's own 0xFFF0..., so neither happens with the two
    /// files as written). How many of `other`'s rows came in.
    size_t merge(const PopulationGates& other);

    /// `row_id` stands under the gate `from_row_id` stands under (nothing when that one is ungated): a row the server
    /// made beside a gated one -- world/population_hunting_mix.h's twin of a placement -- is gated as its source is.
    void share(const std::string& row_id, const std::string& from_row_id) {
        if (const auto from = rows_.find(from_row_id); from != rows_.end()) rows_[row_id] = from->second;
    }

    /// Registers `filter` under `filter_id` (if not already present) and binds `row_id` to it without overwriting
    /// an existing gate on `row_id`. Returns true if `row_id` was newly gated.
    bool add_row_gate(const std::string& row_id, uint64_t filter_id, const PopulationFilter& filter);

    /// Looks up a registered filter by ID, or nullptr if not present.
    const PopulationFilter* find_filter(uint64_t filter_id) const;

    /// Overrides `node_level_min`/`node_level_max` on an existing filter by ID.
    /// Returns true if the filter existed and its level range changed.
    bool set_filter_node_level_range(uint64_t filter_id, int min_level, int max_level);

private:
    std::unordered_map<uint64_t, PopulationFilter> filters_;
    std::unordered_map<std::string, uint64_t> rows_;   // row id -> filter guid
};

}  // namespace aoc::world
