#include "features/freeholds/data/freehold_plant_catalog.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>
#include <utility>

namespace aoc::freeholds {

namespace {
using Json = nlohmann::json;

[[noreturn]] void malformed(const std::string& what) { throw std::runtime_error("freehold-plantables.json: " + what); }

// "0x5429e761c5bd0dde": a positive record id that fits 64 bits, the way the other design records write theirs.
uint64_t parse_id(const std::string& text, const std::string& plant) {
    std::string_view digits = text;
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits.remove_prefix(2);
    uint64_t value = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
    if (error != std::errc{} || end != digits.data() + digits.size() || value == 0)
        malformed(plant + ": \"" + text + "\" is not a record id");
    return value;
}

uint64_t id_field(const Json& entry, const char* key, const std::string& plant) {
    const Json& value = entry.at(key);
    if (!value.is_string()) malformed(plant + ": \"" + key + "\" is not a string");
    return parse_id(value.get<std::string>(), plant);
}

// A growth state: an EFoliageState number from Infancy (0) to Adult (2). nlohmann's get<uint32_t>() turns -1 into 4294967295 and
// cuts 1.5 to 1 without a word: a state the file does not hold must refuse, not become another one. Empty (3) is no state to grow to.
uint32_t state_field(const Json& entry, const char* key, const std::string& plant) {
    const Json& value = entry.at(key);
    if (!value.is_number_integer()) malformed(plant + ": \"" + key + "\" is not a whole number");
    const int64_t found = value.get<int64_t>();
    if (found < 0 || found > 2) malformed(plant + ": \"" + key + "\" " + std::to_string(found) + " is not a state from 0 to 2");
    return static_cast<uint32_t>(found);
}

// A harvested node's life in seconds: a number from 0 up (the whole number 25 reads like 25.0). The JSON reader itself refuses a number
// past a double's range (1e999: nlohmann's out_of_range 406, "number overflow parsing"; the catch in from_json makes it the loader's
// refusal), and JSON has no NaN, so a negative number is the only one left to turn away here. A record has to say it, or a missing
// value would read as 0 and pass for a node that lasts no time; a null, a string, a boolean and a negative number refuse too.
double lifetime_field(const Json& entry, const char* key, const std::string& plant) {
    const auto found = entry.find(key);
    if (found == entry.end() || found->is_null()) malformed(plant + ": \"" + key + "\" is missing");
    if (!found->is_number()) malformed(plant + ": \"" + key + "\" is not a number");
    const double seconds = found->get<double>();
    if (seconds < 0) malformed(plant + ": \"" + key + "\" " + std::to_string(seconds) + " is below 0");
    return seconds;
}

PlantKind read_kind(const Json& value, const std::string& plant) {
    if (!value.is_string()) malformed(plant + ": \"kind\" is not a string");
    const std::string& kind = value.get_ref<const std::string&>();
    if (kind == "tree") return PlantKind::Tree;
    if (kind == "crop") return PlantKind::Crop;
    malformed(plant + ": the kind \"" + kind + "\" is neither tree nor crop");
}
}  // namespace

FreeholdPlantCatalog FreeholdPlantCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

FreeholdPlantCatalog FreeholdPlantCatalog::from_json(const std::string& text) {
    FreeholdPlantCatalog catalog;
    try {
        const auto document = Json::parse(text);
        const auto& records = document.at("records");
        if (!records.is_array()) malformed("\"records\" is not a list");
        std::set<std::string> names;
        std::set<uint64_t> rootballs;
        std::set<uint64_t> record_ids;
        std::vector<bool> ghosts;   // per record, in file order: its own placement ghost goes green; read here and kept no longer
        for (const auto& entry : records) {
            FreeholdPlantable plant;
            const Json& name = entry.at("name");
            if (!name.is_string() || name.get_ref<const std::string&>().empty()) malformed("a record has no name");
            plant.name = name.get<std::string>();
            plant.kind = read_kind(entry.at("kind"), plant.name);
            plant.rootball_id = id_field(entry, "rootball", plant.name);
            plant.record_id = id_field(entry, "record", plant.name);
            plant.actor_def_id = id_field(entry, "actor_def", plant.name);
            if (entry.contains("adult_actor_def")) plant.adult_actor_def_id = id_field(entry, "adult_actor_def", plant.name);   // optional: absent keeps actor_def
            plant.min_state = state_field(entry, "min_state", plant.name);
            plant.max_state = state_field(entry, "max_state", plant.name);
            const Json& ghost_value = entry.at("ghost");
            if (!ghost_value.is_boolean()) malformed(plant.name + ": \"ghost\" is not a boolean");
            const bool ghost = ghost_value.get<bool>();
            plant.mesh_lifetime_s = lifetime_field(entry, "mesh_lifetime_s", plant.name);
            if (plant.min_state > plant.max_state)
                malformed(plant.name + ": min_state " + std::to_string(plant.min_state) + " is above max_state " + std::to_string(plant.max_state));
            if (!names.insert(plant.name).second) malformed(plant.name + ": its name occurs twice");
            if (!rootballs.insert(plant.rootball_id).second) malformed(plant.name + ": its Rooting Ball occurs twice");
            if (!record_ids.insert(plant.record_id).second) malformed(plant.name + ": its record id occurs twice");
            ghosts.push_back(ghost);
            catalog.plants_.push_back(std::move(plant));
        }
        // Resolved once the whole file is read: a stand-in may come after the record that needs it.
        for (size_t i = 0; i < catalog.plants_.size(); ++i) {
            FreeholdPlantable& plant = catalog.plants_[i];
            if (ghosts[i]) {
                plant.preview_record_id = plant.record_id;
                continue;
            }
            const char* wanted = plant.kind == PlantKind::Tree ? kTreeStandIn : kCropStandIn;
            const FreeholdPlantable* stand_in = catalog.find_by_name(wanted);
            if (!stand_in) malformed(plant.name + ": its stand-in " + wanted + " is not in the file");
            if (!ghosts[static_cast<size_t>(stand_in - catalog.plants_.data())])
                malformed(plant.name + ": its stand-in " + wanted + " is not a ghost record");
            if (stand_in->kind != plant.kind) malformed(plant.name + ": its stand-in " + wanted + " is of the other kind");
            plant.preview_record_id = stand_in->record_id;
        }
    } catch (const Json::exception& error) {
        malformed(error.what());
    }
    return catalog;
}

const FreeholdPlantable* FreeholdPlantCatalog::find_by_rootball(uint64_t item_id) const {
    for (const auto& plant : plants_)
        if (plant.rootball_id == item_id) return &plant;
    return nullptr;
}

const FreeholdPlantable* FreeholdPlantCatalog::find_by_record(uint64_t record_id) const {
    for (const auto& plant : plants_)
        if (plant.record_id == record_id) return &plant;
    return nullptr;
}

const FreeholdPlantable* FreeholdPlantCatalog::find_by_name(const std::string& name) const {
    for (const auto& plant : plants_)
        if (plant.name == name) return &plant;
    return nullptr;
}

}  // namespace aoc::freeholds
