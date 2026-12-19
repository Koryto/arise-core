#include "world/population_gates.h"

#include <nlohmann/json.hpp>
#include <fstream>

namespace aoc::world {
namespace {

uint64_t parse_guid(const std::string& text) {
    try { return text.empty() ? 0 : std::stoull(text, nullptr, 16); } catch (const std::exception&) { return 0; }
}

nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return nullptr;
    try {
        nlohmann::json document;
        input >> document;
        return document;
    } catch (const std::exception&) {
        return nullptr;
    }
}

}  // namespace

PopulationGates PopulationGates::load(const std::filesystem::path& gates, const std::filesystem::path& zois) {
    PopulationGates out;
    const auto document = read_json(gates);
    if (!document.is_object()) return out;
    // ZOIRecord.guid -> city_node_id.guid, for the filters that name a zone rather than its node.
    std::unordered_map<uint64_t, int64_t> node_of_zoi;
    try {
        if (const auto zones = read_json(zois); zones.is_object())
            for (const auto& record : zones.value("records", nlohmann::json::array())) {
                if (!record.is_object() || !record.value("city_node_id", nlohmann::json{}).is_object()) continue;
                const auto zoi = parse_guid(record.value("guid", std::string{}));
                const auto node = parse_guid(record.at("city_node_id").value("guid", std::string{}));
                if (zoi && node) node_of_zoi.emplace(zoi, static_cast<int64_t>(node));
            }
    } catch (const std::exception&) {
        node_of_zoi.clear();   // not the shape the export writes: zone filters then name no node and let their rows stand
    }
    try {
        for (const auto& [guid_text, row] : document.at("filters").items()) {
            const auto guid = parse_guid(guid_text);
            if (!guid || !row.is_object()) continue;
            PopulationFilter filter;
            filter.name = row.value("name", std::string{});
            if (const auto& time = row.value("time_of_day", nlohmann::json{}); time.is_array() && time.size() == 2)
                filter.time_of_day = std::pair{time[0].get<int>(), time[1].get<int>()};
            for (const auto& node : row.value("node_ids", nlohmann::json::array()))
                if (const auto guid_node = parse_guid(node.get<std::string>())) filter.nodes.push_back(static_cast<int64_t>(guid_node));
            for (const auto& zoi : row.value("zoi_ids", nlohmann::json::array()))
                if (const auto it = node_of_zoi.find(parse_guid(zoi.get<std::string>())); it != node_of_zoi.end())
                    filter.nodes.push_back(it->second);
            filter.node_level_min = row.value("node_level_min", 0);
            filter.node_level_max = row.value("node_level_max", 6);
            if (const auto& unknown = row.value("unknown_level", nlohmann::json{}); unknown.is_number_integer())
                filter.unknown_level = unknown.get<int>();
            for (const char* key : {"cultures", "node_types", "biomes", "weather", "required_tags"})
                if (!row.value(key, nlohmann::json::array()).empty()) filter.other_conditions = true;
            // Seasons by their ESeason names; a name that is none of them stays an unmodelled condition.
            for (const auto& name : row.value("seasons", nlohmann::json::array())) {
                const auto season = name.is_string() ? parse_season(name.get<std::string>()) : std::nullopt;
                if (season) filter.seasons |= static_cast<uint8_t>(1u << static_cast<unsigned>(*season));
                else filter.other_conditions = true;
            }
            out.filters_.emplace(guid, std::move(filter));
        }
        for (const auto& [row_id, entry] : document.at("rows").items()) {
            if (!entry.is_object()) continue;
            const auto guid = parse_guid(entry.value("filter", std::string{}));
            if (guid && out.filters_.count(guid)) out.rows_.emplace(row_id, guid);
        }
    } catch (const std::exception&) {
        return PopulationGates{};   // not the tool's shape: gate nothing rather than half of it
    }
    return out;
}

const PopulationFilter* PopulationGates::filter_of(const std::string& row_id) const {
    const auto row = rows_.find(row_id);
    if (row == rows_.end()) return nullptr;
    const auto filter = filters_.find(row->second);
    return filter == filters_.end() ? nullptr : &filter->second;
}

bool PopulationGates::hour_in(double hour, int start, int end) {
    // [start, end), wrapping past midnight when start > end; an empty window holds no hour. The same rule as the
    // client's IsDailyTimeInRange as MR !140's world_time.h reads it; no shipped filter has start == end.
    if (start == end) return false;
    return start < end ? (hour >= start && hour < end) : (hour >= start || hour < end);
}

bool PopulationGates::open(const PopulationFilter& filter, const World& world) const {
    if (filter.time_of_day && !hour_in(world.hour, filter.time_of_day->first, filter.time_of_day->second)) return false;
    // A non-empty Seasons list without the current season fails (protocol-ref, "Failed Season filter": returns
    // ESpawnFilterFailType::Season, docs/seasons.md); an empty list passes. No world season, no judgement.
    if (filter.seasons && world.season && !(filter.seasons & (1u << static_cast<unsigned>(*world.season)))) return false;
    // A level range narrower than Wilderness..Metropolis, held against every node the filter names: the row stands
    // while any of them is in range. A node this server has no level for lets it stand -- or, for a filter that says
    // so (`unknown_level`), is judged at that level.
    if (!filter.nodes.empty() && (filter.node_level_min > 0 || filter.node_level_max < 6)) {
        bool known = false, in_range = false;
        for (const auto node : filter.nodes) {
            std::optional<int> level = filter.unknown_level;
            if (world.node_levels)
                if (const auto it = world.node_levels->find(node); it != world.node_levels->end()) level = it->second;
            if (!level) continue;
            known = true;
            if (*level >= filter.node_level_min && *level <= filter.node_level_max) in_range = true;
        }
        if (known && !in_range) return false;
    }
    return true;
}

bool PopulationGates::open(const std::string& row_id, const World& world) const {
    const auto* filter = filter_of(row_id);
    return !filter || open(*filter, world);
}

std::vector<SlotAlternative> PopulationGates::describe_slot(const std::vector<std::string>& row_ids,
                                                           const std::vector<double>& chances, const World& world) const {
    std::vector<SlotAlternative> out;
    for (size_t i = 0; i < row_ids.size(); ++i)
        out.push_back({i < chances.size() ? chances[i] : 0.0, filter_of(row_ids[i]) != nullptr, open(row_ids[i], world)});
    return out;
}

SlotVerdict judge_slot(const std::vector<SlotAlternative>& alternatives, bool current_open, double roll) {
    if (current_open) return {};
    double total = 0;
    for (const auto& alternative : alternatives)
        if (alternative.gated && alternative.open) total += alternative.chance;
    if (total <= 0) return {SlotVerdict::Kind::Hold, 0};
    double left = roll * total;
    size_t last = 0;
    for (size_t i = 0; i < alternatives.size(); ++i) {
        if (!alternatives[i].gated || !alternatives[i].open) continue;
        last = i;
        if (left < alternatives[i].chance) return {SlotVerdict::Kind::Redraw, i};
        left -= alternatives[i].chance;
    }
    return {SlotVerdict::Kind::Redraw, last};   // rounding at the top of the range
}

size_t PopulationGates::merge(const PopulationGates& other) {
    std::unordered_map<uint64_t, bool> usable;   // other's filter id -> whether its rows may come in
    for (const auto& [guid, filter] : other.filters_) {
        const auto [it, fresh] = filters_.emplace(guid, filter);
        const auto& kept = it->second;
        usable[guid] = fresh || (kept.name == filter.name && kept.nodes == filter.nodes &&
                                 kept.node_level_min == filter.node_level_min &&
                                 kept.node_level_max == filter.node_level_max && kept.time_of_day == filter.time_of_day &&
                                 kept.other_conditions == filter.other_conditions && kept.seasons == filter.seasons &&
                                 kept.unknown_level == filter.unknown_level);
    }
    size_t added = 0;
    for (const auto& [row, guid] : other.rows_) {
        const auto it = usable.find(guid);
        if (it == usable.end() || !it->second) continue;
        added += rows_.emplace(row, guid).second;
    }
    return added;
}

bool PopulationGates::add_row_gate(const std::string& row_id, uint64_t filter_id, const PopulationFilter& filter) {
    if (row_id.empty() || !filter_id || rows_.count(row_id) > 0) return false;
    filters_.try_emplace(filter_id, filter);
    rows_.emplace(row_id, filter_id);
    return true;
}

const PopulationFilter* PopulationGates::find_filter(uint64_t filter_id) const {
    const auto it = filters_.find(filter_id);
    return it == filters_.end() ? nullptr : &it->second;
}

bool PopulationGates::set_filter_node_level_range(uint64_t filter_id, int min_level, int max_level) {
    const auto it = filters_.find(filter_id);
    if (it == filters_.end()) return false;
    if (it->second.node_level_min == min_level && it->second.node_level_max == max_level) return false;
    it->second.node_level_min = min_level;
    it->second.node_level_max = max_level;
    return true;
}

PopulationGates::Unmodelled PopulationGates::unmodelled() const {
    Unmodelled counts;
    for (const auto& [row, guid] : rows_) {
        const auto& filter = filters_.at(guid);
        if (filter.other_conditions) ++counts.rows_with_other_conditions;
        if (filter.nodes.empty() && (filter.node_level_min > 0 || filter.node_level_max < 6)) ++counts.rows_with_nodeless_level_range;
    }
    return counts;
}

}  // namespace aoc::world
