#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_layout.h"
#include "world/monster_population.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace aoc::freeholds {

namespace {
using Json = nlohmann::json;

[[noreturn]] void malformed(const std::string& what) { throw std::runtime_error("freehold-estates.json: " + what); }

// "0x5429e75deb170004": a positive record id that fits an int64, the way the other design records write theirs.
int64_t record_id(const std::string& text) {
    std::string_view digits = text;
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits.remove_prefix(2);
    uint64_t value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
    if (error != std::errc{} || end != digits.data() + digits.size() || value == 0 || value > INT64_MAX)
        malformed("\"" + text + "\" is not a record id");
    return static_cast<int64_t>(value);
}

// A number the file writes as a whole number that an int64 holds. nlohmann's get<int64_t>() cuts 0.5 to 0 and wraps a
// number above INT64_MAX negative, and get<uint32_t>() turns -1 into 4294967295, each without a word: a value the file
// does not hold must refuse, not become another one.
int64_t whole_number(const Json& value, const std::string& what) {
    if (!value.is_number_integer()) malformed(what + " is not a whole number");
    if (value.is_number_unsigned() && value.get<uint64_t>() > static_cast<uint64_t>(INT64_MAX))
        malformed(what + " does not fit 64 bits");
    return value.get<int64_t>();
}

uint32_t read_replication_id(const Json& value, const std::string& estate) {
    const int64_t found = whole_number(value, estate + ": its ReplicationID");
    if (found < 0 || found > static_cast<int64_t>(UINT32_MAX))
        malformed(estate + ": ReplicationID " + std::to_string(found) + " is not a 32-bit unsigned number");
    return static_cast<uint32_t>(found);
}

std::array<int64_t, 3> corner(const Json& value, const std::string& estate) {
    if (!value.is_array() || value.size() != 3) malformed(estate + ": a box corner is not three numbers");
    std::array<int64_t, 3> found{};
    for (size_t axis = 0; axis < 3; ++axis) found[axis] = whole_number(value[axis], estate + ": a box corner");
    return found;
}

// One of a placement's numbers: a JSON number (a whole one or not), and a finite one. A string, a boolean or null is not a
// number, and a missing key is not a zero.
double placement_number(const Json& placement, const char* key, const std::string& estate) {
    const Json& value = placement.at(key);
    if (!value.is_number()) malformed(estate + ": its placement's \"" + key + "\" is not a number");
    const double found = value.get<double>();
    if (!std::isfinite(found)) malformed(estate + ": its placement's \"" + key + "\" is not a finite number");
    return found;
}

// A placement's number that may be null: the house decal depth, which a medium estate's house has none of (docs/freeholds.md,
// "Two measurements the file keeps"). Null is no number, not a zero; any other value is placement_number's. The key itself must be
// there all the same: a missing key is not a null.
std::optional<double> placement_number_or_null(const Json& placement, const char* key, const std::string& estate) {
    if (placement.at(key).is_null()) return std::nullopt;
    return placement_number(placement, key, estate);
}

EstatePlacement read_placement(const Json& value, const std::string& estate, const std::optional<EstateBox>& box) {
    if (!value.is_object()) malformed(estate + ": its placement is not an object");
    EstatePlacement found;
    found.x = placement_number(value, "x", estate);
    found.y = placement_number(value, "y", estate);
    found.z = placement_number(value, "z", estate);
    found.yaw = placement_number(value, "yaw", estate);
    found.well_z = placement_number(value, "well_z", estate);
    found.spread = placement_number(value, "spread", estate);
    found.house_decal_depth = placement_number_or_null(value, "house_decal_depth", estate);
    if (found.yaw < 0 || found.yaw >= 360) malformed(estate + ": its placement's yaw " + std::to_string(found.yaw) + " is not in [0, 360)");
    if (found.spread < 0) malformed(estate + ": its placement's spread " + std::to_string(found.spread) + " is below 0");
    if (!box) malformed(estate + ": a placement on an estate without a box");
    // The origin is on the estate's ground. Only x and y are asked: the box's z spans the painted cells, not the ground.
    if (found.x < static_cast<double>(box->min[0]) || found.x >= static_cast<double>(box->max[0]) ||
        found.y < static_cast<double>(box->min[1]) || found.y >= static_cast<double>(box->max[1]))
        malformed(estate + ": its placement's origin lies outside its box");
    return found;
}
}  // namespace

FreeholdEstateCatalog FreeholdEstateCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

FreeholdEstateCatalog FreeholdEstateCatalog::from_json(const std::string& text) {
    FreeholdEstateCatalog catalog;
    try {
        const auto document = Json::parse(text);
        const auto& records = document.at("records");
        if (!records.is_array()) malformed("\"records\" is not a list");
        std::set<int64_t> ids;
        std::set<uint32_t> replication_ids;
        for (const auto& entry : records) {
            FreeholdEstate estate;
            estate.id = record_id(entry.at("guid").get<std::string>());
            estate.name = entry.at("name").get<std::string>();
            estate.replication_id = read_replication_id(entry.at("replication_id"), estate.name);
            if (estate.name.empty()) malformed("a record has no name");
            if (estate.replication_id == 0) malformed(estate.name + ": ReplicationID 0");
            if (!ids.insert(estate.id).second) malformed(estate.name + ": its record id occurs twice");
            if (!replication_ids.insert(estate.replication_id).second)
                malformed(estate.name + ": its ReplicationID occurs twice");
            const auto& box = entry.at("box");
            if (!box.is_null()) {
                EstateBox found;
                found.min = corner(box.at("min"), estate.name);
                found.max = corner(box.at("max"), estate.name);
                for (size_t axis = 0; axis < 3; ++axis)
                    if (found.min[axis] >= found.max[axis]) malformed(estate.name + ": an empty box");
                estate.box = found;
            }
            // Absent or null: nothing stands on the estate. The generator writes null; a hand-written record may leave it out.
            const auto placement = entry.find("placement");
            if (placement != entry.end() && !placement->is_null())
                estate.placement = read_placement(*placement, estate.name, estate.box);
            catalog.estates_.push_back(std::move(estate));
        }
    } catch (const Json::exception& error) {
        malformed(error.what());
    }
    std::sort(catalog.estates_.begin(), catalog.estates_.end(),
              [](const FreeholdEstate& a, const FreeholdEstate& b) { return a.replication_id < b.replication_id; });
    return catalog;
}

const FreeholdEstate* FreeholdEstateCatalog::find(int64_t id) const {
    for (const auto& estate : estates_)
        if (estate.id == id) return &estate;
    return nullptr;
}

aoc::world::NameMatch<FreeholdEstate> FreeholdEstateCatalog::matching(const std::string& typed) const {
    std::vector<const FreeholdEstate*> all;
    all.reserve(estates_.size());
    for (const auto& estate : estates_) all.push_back(&estate);
    return aoc::world::match_name(all, typed, [](const FreeholdEstate& estate) {
        return std::array<std::string_view, 1>{estate.name};
    });
}

std::vector<const FreeholdEstate*> FreeholdEstateCatalog::containing(double x, double y, double z) const {
    std::vector<const FreeholdEstate*> holders;
    for (const auto& estate : estates_)
        if (estate.box && estate.box->contains(x, y, z)) holders.push_back(&estate);
    return holders;
}

std::vector<EstateBox> FreeholdEstateCatalog::load_harbinger_zone_boxes(const std::filesystem::path& design_dir) {
    const auto rules_path = design_dir / "harbinger-rules.json";
    const auto events_path = design_dir / "world-events.json";
    std::ifstream rules_file(rules_path);
    std::ifstream events_file(events_path);
    if (!rules_file || !events_file) return {};

    std::vector<EstateBox> zones;
    try {
        const auto rules = Json::parse(rules_file);
        const auto events = Json::parse(events_file);
        const auto regions_it = rules.find("regions");
        const auto locations_it = events.find("locations");
        if (regions_it == rules.end() || !regions_it->is_array() ||
            locations_it == events.end() || !locations_it->is_object())
            return {};

        for (const auto& region : *regions_it) {
            if (!region.is_object()) continue;
            const auto loc_id_it = region.find("location");
            if (loc_id_it == region.end() || !loc_id_it->is_string()) continue;
            const auto loc_it = locations_it->find(loc_id_it->get<std::string>());
            if (loc_it == locations_it->end() || !loc_it->is_object()) continue;
            const auto ext_it = loc_it->find("extents");
            if (ext_it == loc_it->end() || !ext_it->is_object()) continue;
            const auto min_it = ext_it->find("min");
            const auto max_it = ext_it->find("max");
            if (min_it == ext_it->end() || max_it == ext_it->end() ||
                !min_it->is_array() || !max_it->is_array() || min_it->size() != 3 || max_it->size() != 3)
                continue;

            EstateBox box;
            bool valid = true;
            for (size_t axis = 0; axis < 3; ++axis) {
                if (!(*min_it)[axis].is_number() || !(*max_it)[axis].is_number()) {
                    valid = false;
                    break;
                }
                const double lo = (*min_it)[axis].get<double>();
                const double hi = (*max_it)[axis].get<double>();
                if (!std::isfinite(lo) || !std::isfinite(hi) || lo >= hi) {
                    valid = false;
                    break;
                }
                box.min[axis] = static_cast<int64_t>(std::floor(lo));
                box.max[axis] = static_cast<int64_t>(std::ceil(hi));
            }
            if (valid) zones.push_back(box);
        }
    } catch (const Json::exception&) {
        return {};
    }
    return zones;
}

size_t FreeholdEstateCatalog::clear_placements_in_boxes(const std::vector<EstateBox>& zones) {
    if (zones.empty()) return 0;
    size_t cleared = 0;
    for (auto& estate : estates_) {
        if (!estate.placement) continue;
        const double px = estate.placement->x;
        const double py = estate.placement->y;
        bool overlaps = false;
        for (const auto& zone : zones) {
            const double zmin_x = static_cast<double>(zone.min[0]);
            const double zmax_x = static_cast<double>(zone.max[0]);
            const double zmin_y = static_cast<double>(zone.min[1]);
            const double zmax_y = static_cast<double>(zone.max[1]);
            const bool origin_in = px >= zmin_x && px <= zmax_x && py >= zmin_y && py <= zmax_y;
            const bool box_ov = estate.box &&
                                !(static_cast<double>(estate.box->max[0]) < zmin_x ||
                                  static_cast<double>(estate.box->min[0]) > zmax_x ||
                                  static_cast<double>(estate.box->max[1]) < zmin_y ||
                                  static_cast<double>(estate.box->min[1]) > zmax_y);
            if (origin_in || box_ov) {
                overlaps = true;
                break;
            }
        }
        if (overlaps) {
            estate.placement.reset();
            ++cleared;
        }
    }
    return cleared;
}

size_t FreeholdEstateCatalog::clear_placements_in_harbinger_zones(const std::filesystem::path& design_dir) {
    return clear_placements_in_boxes(load_harbinger_zone_boxes(design_dir));
}

FreeholdMobExclusion exclude_population_near_freeholds(aoc::world::MonsterPopulation& population,
                                                       const FreeholdEstateCatalog& estates, double margin_cm) {
    FreeholdMobExclusion out;
    if (!std::isfinite(margin_cm) || margin_cm < 0.0 || population.placements.empty()) {
        out.kept = population.placements.size();
        return out;
    }

    struct FenceSite {
        FreeholdTransform origin;
        FreeholdBox fence;
        double cos_yaw = 1.0;
        double sin_yaw = 0.0;
        double broad_radius = 0.0;
    };

    constexpr double kPi = 3.14159265358979323846;
    std::vector<FenceSite> sites;
    sites.reserve(estates.size());
    for (const auto& estate : estates.estates()) {
        if (!estate.placement) continue;
        const auto variant = FreeholdLayout::variant_of(estate.name);
        if (!variant || !FreeholdLayout::house_stands(*variant, estate.placement->spread, estate.placement->house_decal_depth))
            continue;
        const FreeholdBox fence = FreeholdLayout::fence_bounds(*variant);
        const double max_x = std::max(std::fabs(fence.min[0]), std::fabs(fence.max[0]));
        const double max_y = std::max(std::fabs(fence.min[1]), std::fabs(fence.max[1]));
        const double yaw_rad = estate.placement->yaw * kPi / 180.0;
        sites.push_back(FenceSite{
            FreeholdTransform{estate.placement->x, estate.placement->y, estate.placement->z, estate.placement->yaw},
            fence,
            std::cos(yaw_rad),
            std::sin(yaw_rad),
            std::hypot(max_x, max_y) + margin_cm,
        });
    }
    if (sites.empty()) {
        out.kept = population.placements.size();
        return out;
    }

    std::vector<aoc::world::NpcPlacement> kept;
    kept.reserve(population.placements.size());
    for (auto& placement : population.placements) {
        bool excluded = false;
        if (!placement.boss && !placement.rare_spawn) {
            for (const auto& site : sites) {
                if (std::fabs(placement.z_cm - site.origin.z_cm) > kFreeholdMobExclusionVerticalCm) continue;
                const double rx = placement.x_cm - site.origin.x_cm;
                const double ry = placement.y_cm - site.origin.y_cm;
                if (std::fabs(rx) > site.broad_radius || std::fabs(ry) > site.broad_radius) continue;
                const double lx = rx * site.cos_yaw + ry * site.sin_yaw;
                const double ly = -rx * site.sin_yaw + ry * site.cos_yaw;
                if (site.fence.distance_xy(lx, ly) <= margin_cm) {
                    excluded = true;
                    break;
                }
            }
        }
        if (!excluded) {
            kept.push_back(std::move(placement));
            ++out.kept;
            continue;
        }
        ++out.removed;
        population.alternatives.erase(placement.spawn_slot);
        if (const auto it = population.region_counts.find(placement.region);
            it != population.region_counts.end() && it->second && --it->second == 0)
            population.region_counts.erase(it);
    }
    population.placements = std::move(kept);
    return out;
}

}  // namespace aoc::freeholds
