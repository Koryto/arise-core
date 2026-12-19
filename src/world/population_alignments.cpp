// Reads design/population-alignment-overrides.json; the header says what it holds.
#include "world/population_alignments.h"

#include "world/monster_population.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {

/// A guid as the file writes one: decimal for a record key, "0x"-prefixed
/// hex for an alignment id. Zero for anything else.
uint64_t parse_guid(const std::string& text) {
    if (text.empty()) return 0;
    try {
        size_t used = 0;
        const bool hex = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
        const auto value = std::stoull(hex ? text.substr(2) : text, &used, hex ? 16 : 10);
        return used == text.size() - (hex ? 2 : 0) ? value : 0;
    } catch (const std::exception&) {
        return 0;
    }
}

} // namespace

PopulationAlignments PopulationAlignments::load(const std::filesystem::path& path) {
    PopulationAlignments out;
    try {
        std::ifstream input(path);
        if (!input) {
            out.problem_ = "missing";
            return out;
        }
        nlohmann::json document;
        input >> document;
        if (!document.is_object() || document.value("schema_version", 0) != 1 ||
            !document.contains("instances") || !document.at("instances").is_object()) {
            out.problem_ = "not a schema 1 alignment overrides file";
            return out;
        }
        size_t refused = 0;
        std::string first;
        for (const auto& [key, entry] : document.at("instances").items()) {
            SpawnAlignmentRecord record;
            const uint64_t guid = parse_guid(key);
            bool ok = guid != 0 && entry.is_object() && entry.contains("alignments") &&
                      entry.at("alignments").is_array() && !entry.at("alignments").empty();
            if (ok) {
                for (const auto& id : entry.at("alignments")) {
                    const uint64_t alignment = id.is_string() ? parse_guid(id.get<std::string>()) : 0;
                    if (!alignment) {
                        ok = false;
                        break;
                    }
                    record.alignments.push_back(alignment);
                }
                const auto flag = entry.find("without_guids");
                if (flag != entry.end()) {
                    if (flag->is_boolean())
                        record.without_guids = flag->get<bool>();
                    else
                        ok = false;
                }
            }
            if (!ok) {
                if (!refused++) first = key;
                continue;
            }
            out.instances_.emplace(guid, std::move(record));
        }
        if (refused)
            out.problem_ = std::to_string(refused) + " entr" + (refused == 1 ? "y" : "ies") +
                           " refused, the first " + first;
    } catch (const std::exception& error) {
        out.instances_.clear();
        out.problem_ = error.what();
    }
    return out;
}

const SpawnAlignmentRecord* PopulationAlignments::find(uint64_t spawn_record) const {
    if (!spawn_record) return nullptr;
    const auto it = instances_.find(spawn_record);
    return it == instances_.end() ? nullptr : &it->second;
}

bool PopulationAlignments::apply(NpcPlacement& placement) const {
    const auto* record = find(placement.spawn_record);
    if (!record) {
        placement.spawn_alignments.clear();
        placement.spawn_alignments_without_guids = false;
        return false;
    }
    placement.spawn_alignments = record->alignments;
    placement.spawn_alignments_without_guids = record->without_guids;
    return true;
}

PopulationAlignments::Applied PopulationAlignments::apply(MonsterPopulation& population) const {
    Applied applied;
    for (auto& placement : population.placements)
        if (apply(placement)) {
            ++applied.placements;
            if (placement.spawn_alignments_without_guids) ++applied.without_guids;
        }
    for (auto& [slot, choices] : population.alternatives)
        for (auto& choice : choices)
            if (apply(choice.placement)) ++applied.alternatives;
    return applied;
}

} // namespace aoc::world
