#include "abilities/ability_catalog.h"

#include <charconv>

namespace aoc::abilities {

size_t AbilityCatalog::adopt_montage_groups(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return 0;
    nlohmann::json document;
    input >> document;
    if (!document.is_object() || !document.contains("abilities") || !document["abilities"].is_array())
        return 0;

    size_t adopted = 0;
    for (const auto& row : document["abilities"]) {
        if (!row.is_object()) continue;
        const auto id_text = row.value("ability_id", std::string{});
        if (id_text.size() < 3 || id_text.rfind("0x", 0) != 0) continue;
        uint64_t ability_id = 0;
        const char* const end = id_text.data() + id_text.size();
        const auto parsed = std::from_chars(id_text.data() + 2, end, ability_id, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end) continue;

        auto* definition = mutable_find(ability_id);
        if (!definition) continue;
        const auto row_name = row.value("ability", std::string{});
        if (!row_name.empty() && definition->name != row_name) continue;

        const auto groups = row.find("groups");
        if (groups == row.end() || !groups->is_array()) continue;
        for (const auto& entry : *groups) {
            if (!entry.is_string()) continue;
            const auto& group = entry.get_ref<const std::string&>();
            if (group.empty()) continue;
            definition->montage_group = group;
            ++adopted;
            break;
        }
    }
    return adopted;
}

}  // namespace aoc::abilities
