#include "net/bot_poi.h"

#include "stats/stat_sheet.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

namespace aoc::net {
namespace {

double flat_distance(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    const double dx = a[0] - b[0], dy = a[1] - b[1];
    return std::sqrt(dx * dx + dy * dy);
}

std::string lower(const std::string& text) {
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}

std::variant<std::array<double, 3>, std::string> point_of(const nlohmann::json& json, const std::string& where) {
    if (!json.is_array() || json.size() != 3 || !std::all_of(json.begin(), json.end(), [](const auto& v) { return v.is_number(); }))
        return where + " is not [x, y, z]";
    return std::array<double, 3>{json[0].get<double>(), json[1].get<double>(), json[2].get<double>()};
}

std::variant<BotPoiPlace, std::string> parse_place(const nlohmann::json& json, const std::string& where) {
    if (!json.is_object() || !json.contains("name") || !json.at("name").is_string() || !json.contains("at"))
        return where + " needs a name and an at [x, y, z]";
    auto at = point_of(json.at("at"), where + ".at");
    if (const auto* why = std::get_if<std::string>(&at)) return *why;
    BotPoiPlace out;
    out.name = json.at("name").get<std::string>();
    out.at = std::get<std::array<double, 3>>(at);
    if (json.contains("approximate") && json.at("approximate").is_boolean()) out.approximate = json.at("approximate").get<bool>();
    return out;
}

}  // namespace

const BotPoiPlace* BotPoiTown::nearest_poi(const std::string& category, const std::array<double, 3>& from) const {
    const auto it = pois.find(category);
    if (it == pois.end() || it->second.empty()) return nullptr;
    const BotPoiPlace* best = &it->second.front();
    double best_d = flat_distance(best->at, from);
    for (const auto& place : it->second) {
        const double d = flat_distance(place.at, from);
        if (d < best_d) best = &place, best_d = d;
    }
    return best;
}

const BotPoiCamp* BotPoiTown::nearest_camp(const std::array<double, 3>& from) const {
    if (camps.empty()) return nullptr;
    const BotPoiCamp* best = &camps.front();
    double best_d = flat_distance(best->center, from);
    for (const auto& camp : camps) {
        const double d = flat_distance(camp.center, from);
        if (d < best_d) best = &camp, best_d = d;
    }
    return best;
}

const BotPoiCamp* BotPoiTown::camp_named(const std::string& name) const {
    for (const auto& camp : camps)
        if (stats::ci_equals(camp.name, name)) return &camp;
    return nullptr;
}

std::variant<BotPoiBook, std::string> BotPoiBook::parse(const nlohmann::json& json) {
    if (!json.is_object() || !json.contains("towns") || !json.at("towns").is_array())
        return std::string("not an object with a \"towns\" list");
    BotPoiBook book;
    for (const auto& raw_town : json.at("towns")) {
        if (!raw_town.is_object() || !raw_town.contains("name") || !raw_town.at("name").is_string() ||
            !raw_town.contains("center") || !raw_town.contains("radius_cm") || !raw_town.at("radius_cm").is_number())
            return std::string("a town needs a name, a center [x, y, z] and a radius_cm");
        BotPoiTown town;
        town.name = raw_town.at("name").get<std::string>();
        auto center = point_of(raw_town.at("center"), town.name + ".center");
        if (const auto* why = std::get_if<std::string>(&center)) return *why;
        town.center = std::get<std::array<double, 3>>(center);
        town.radius_cm = raw_town.at("radius_cm").get<double>();
        if (raw_town.contains("node_type") && raw_town.at("node_type").is_string())
            town.node_type = raw_town.at("node_type").get<std::string>();
        if (raw_town.contains("gates") && raw_town.at("gates").is_array())
            for (const auto& raw_gate : raw_town.at("gates")) {
                auto gate = parse_place(raw_gate, town.name + ".gates[]");
                if (const auto* why = std::get_if<std::string>(&gate)) return *why;
                town.gates.push_back(std::get<BotPoiPlace>(gate));
            }
        if (raw_town.contains("pois") && raw_town.at("pois").is_object())
            for (const auto& [category, raw_places] : raw_town.at("pois").items()) {
                if (!raw_places.is_array()) return std::string(town.name + ".pois." + category + " is not a list");
                std::vector<BotPoiPlace> places;
                for (const auto& raw_place : raw_places) {
                    auto place = parse_place(raw_place, town.name + ".pois." + category + "[]");
                    if (const auto* why = std::get_if<std::string>(&place)) return *why;
                    places.push_back(std::get<BotPoiPlace>(place));
                }
                town.pois.emplace(category, std::move(places));
            }
        if (raw_town.contains("camps") && raw_town.at("camps").is_array())
            for (const auto& raw_camp : raw_town.at("camps")) {
                if (!raw_camp.is_object() || !raw_camp.contains("name") || !raw_camp.at("name").is_string() ||
                    !raw_camp.contains("center") || !raw_camp.contains("radius_cm") || !raw_camp.at("radius_cm").is_number())
                    return std::string(town.name + ": a camp needs a name, a center and a radius_cm");
                BotPoiCamp camp;
                camp.name = raw_camp.at("name").get<std::string>();
                auto camp_center = point_of(raw_camp.at("center"), camp.name + ".center");
                if (const auto* why = std::get_if<std::string>(&camp_center)) return *why;
                camp.center = std::get<std::array<double, 3>>(camp_center);
                camp.radius_cm = raw_camp.at("radius_cm").get<double>();
                if (raw_camp.contains("creatures") && raw_camp.at("creatures").is_array())
                    for (const auto& raw_creature : raw_camp.at("creatures")) {
                        if (!raw_creature.is_object() || !raw_creature.contains("name") || !raw_creature.at("name").is_string())
                            return std::string(camp.name + ": a creature needs a name");
                        BotPoiCreature creature;
                        creature.name = raw_creature.at("name").get<std::string>();
                        if (raw_creature.contains("level_min") && raw_creature.at("level_min").is_number())
                            creature.level_min = raw_creature.at("level_min").get<int>();
                        if (raw_creature.contains("level_max") && raw_creature.at("level_max").is_number())
                            creature.level_max = raw_creature.at("level_max").get<int>();
                        if (raw_creature.contains("count") && raw_creature.at("count").is_number())
                            creature.count = raw_creature.at("count").get<int>();
                        camp.creatures.push_back(std::move(creature));
                    }
                town.camps.push_back(std::move(camp));
            }
        book.towns.push_back(std::move(town));
    }
    return book;
}

std::optional<BotPoiBook> BotPoiBook::load(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::exists(path, error) || error) return std::nullopt;
    std::ifstream file(path);
    if (!file) return std::nullopt;
    nlohmann::json json;
    file >> json;
    auto parsed = parse(json);
    if (const auto* why = std::get_if<std::string>(&parsed))
        throw std::runtime_error(path.string() + ": " + *why);
    return std::get<BotPoiBook>(std::move(parsed));
}

const BotPoiTown* BotPoiBook::town_named(const std::string& name) const {
    for (const auto& town : towns)
        if (stats::ci_equals(town.name, name)) return &town;
    const BotPoiTown* match = nullptr;
    const std::string wanted = lower(name);
    for (const auto& town : towns)
        if (lower(town.name).find(wanted) != std::string::npos) {
            if (match) return nullptr;   // more than one: ambiguous
            match = &town;
        }
    return match;
}

const BotPoiTown* BotPoiBook::nearest_town(const std::array<double, 3>& at) const {
    if (towns.empty()) return nullptr;
    const BotPoiTown* best = &towns.front();
    double best_d = flat_distance(best->center, at);
    for (const auto& town : towns) {
        const double d = flat_distance(town.center, at);
        if (d < best_d) best = &town, best_d = d;
    }
    return best;
}

namespace {

std::variant<std::pair<const BotPoiTown*, std::string>, std::string> split(const BotPoiBook& book, const std::string& place) {
    const auto colon = place.find(':');
    if (colon == std::string::npos) return std::string("\"" + place + "\" needs a town and a category, \"<Town>:<category>\"");
    const std::string town_name = place.substr(0, colon);
    const std::string rest = place.substr(colon + 1);
    const BotPoiTown* town = book.town_named(town_name);
    if (!town) return std::string("\"" + town_name + "\" is not a town bot_poi.json knows (or it names more than one)");
    return std::make_pair(town, rest);
}

}  // namespace

std::variant<std::array<double, 3>, std::string> resolve_bot_place(const BotPoiBook& book, const std::string& place,
                                                                    const BotPlace& from) {
    auto split_result = split(book, place);
    if (const auto* why = std::get_if<std::string>(&split_result)) return *why;
    const auto [town, rest] = std::get<std::pair<const BotPoiTown*, std::string>>(split_result);
    const std::array<double, 3> from_at{from.x, from.y, from.z};
    const auto camp_colon = rest.find(':');
    if (stats::ci_equals(rest.substr(0, camp_colon == std::string::npos ? rest.size() : camp_colon), "camp")) {
        if (camp_colon != std::string::npos) {
            const std::string camp_name = rest.substr(camp_colon + 1);
            const BotPoiCamp* camp = town->camp_named(camp_name);
            if (!camp) return std::string("\"" + camp_name + "\" is not a camp of " + town->name + " bot_poi.json knows");
            return camp->center;
        }
        const BotPoiCamp* camp = town->nearest_camp(from_at);
        if (!camp) return std::string(town->name + " has no camp in bot_poi.json");
        return camp->center;
    }
    if (stats::ci_equals(rest, "gate")) {
        if (town->gates.empty()) return std::string(town->name + " has no gate in bot_poi.json");
        const BotPoiPlace* best = &town->gates.front();
        double best_d = flat_distance(best->at, from_at);
        for (const auto& candidate : town->gates) {
            const double d = flat_distance(candidate.at, from_at);
            if (d < best_d) best = &candidate, best_d = d;
        }
        return best->at;
    }
    const BotPoiPlace* poi = town->nearest_poi(rest, from_at);
    if (!poi) return std::string(town->name + " has no \"" + rest + "\" in bot_poi.json");
    return poi->at;
}

std::variant<std::vector<std::array<double, 3>>, std::string> resolve_bot_patrol(const BotPoiBook& book,
                                                                                  const std::string& place) {
    auto split_result = split(book, place);
    if (const auto* why = std::get_if<std::string>(&split_result)) return *why;
    const auto [town, rest] = std::get<std::pair<const BotPoiTown*, std::string>>(split_result);
    if (!stats::ci_equals(rest, "camps")) return std::string("a patrol place is \"<Town>:camps\", not \"" + place + "\"");
    if (town->camps.empty()) return std::string(town->name + " has no camp in bot_poi.json");
    std::vector<std::array<double, 3>> route;
    for (const auto& camp : town->camps) route.push_back(camp.center);
    return route;
}

}  // namespace aoc::net
