// Holds the bodies moved out of alignment_catalog.h.
// The header's own file comment explains the thing.
#include "world/alignment_catalog.h"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>
#include <utility>

namespace aoc::world {

AlignmentCatalog AlignmentCatalog::load(const std::filesystem::path& path) {
    AlignmentCatalog catalog;
    std::ifstream input(path);
    if (!input) return catalog;
    nlohmann::json document;
    input >> document;
    for (const auto& entry : document.value("characters", nlohmann::json::array())) {
        StartingAlignments character;
        character.class_name = entry.value("class_name", std::string{});
        if (character.class_name.empty()) continue;
        for (const auto& alignment : entry.value("alignments", nlohmann::json::array())) {
            const auto id = alignment.value("alignment_id", std::string{});
            if (id.empty()) continue;
            character.alignments.push_back(std::stoull(id, nullptr, 0));
            character.names.push_back(alignment.value("name", std::string{}));
        }
        if (!character.alignments.empty()) catalog.characters_.push_back(std::move(character));
    }
    return catalog;
}

const StartingAlignments* AlignmentCatalog::find(std::string_view class_name) const {
    const auto it = std::find_if(characters_.begin(), characters_.end(),
                                 [&](const auto& character) { return character.class_name == class_name; });
    return it == characters_.end() ? nullptr : &*it;
}

}  // namespace aoc::world
