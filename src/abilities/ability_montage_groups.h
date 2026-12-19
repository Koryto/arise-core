#pragma once
// Which montage slot group an ability plays (design/ability-montage-groups.json,
// design generator). The harvest interrupt asks this, not the
// ability's name: retail's ActivePredicate ends a harvest on DefaultGroup
// (unless General_Sprint is in use) and on EmoteGroup. The rule itself is
// harvest_ended_by_ability (world/gathering/harvest_interrupt.h); this file
// only says which groups an ability plays.
//
// A missing or unreadable file is a problem, not an empty success: the caller
// keeps the older "any admitted ability" interrupt rather than letting every
// harvest run through a cast. A row whose ability_id is not 0x<hex> is
// skipped. An id the file does not name has no group, so the predicate does
// not fail for it.
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

class AbilityMontageGroupCatalog {
public:
    static constexpr const char* kFile = "ability-montage-groups.json";

    struct Flags {
        bool default_group = false;
        bool emote_group = false;
    };

    static AbilityMontageGroupCatalog load(const std::filesystem::path& path) {
        AbilityMontageGroupCatalog catalog;
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            catalog.problem_ = "cannot open " + path.string();
            return catalog;
        }
        nlohmann::json doc;
        try {
            file >> doc;
        } catch (const std::exception& ex) {
            catalog.problem_ = std::string("cannot parse ") + path.string() + ": " + ex.what();
            return catalog;
        }
        if (!doc.is_object() || !doc.contains("abilities") || !doc["abilities"].is_array()) {
            catalog.problem_ = path.string() + " has no abilities array";
            return catalog;
        }
        for (const auto& row : doc["abilities"]) {
            if (!row.is_object()) continue;
            const auto id_text = row.value("ability_id", std::string{});
            const auto id = parse_id(id_text);
            if (!id) continue;
            Flags flags;
            const auto groups = row.find("groups");
            if (groups != row.end() && groups->is_array()) {
                for (const auto& group : *groups) {
                    if (!group.is_string()) continue;
                    const auto& name = group.get_ref<const std::string&>();
                    if (name == "DefaultGroup") flags.default_group = true;
                    else if (name == "EmoteGroup") flags.emote_group = true;
                }
            }
            catalog.by_id_.insert_or_assign(*id, flags);
            const auto ability = row.value("ability", std::string{});
            if (!ability.empty()) catalog.by_name_.insert_or_assign(ability, flags);
            ++catalog.rows_;
        }
        if (catalog.rows_ == 0)
            catalog.problem_ = path.string() + " named no ability";
        return catalog;
    }

    /// True when the file was read and named at least one ability.
    bool ok() const { return problem_.empty(); }
    const std::string& problem() const { return problem_; }
    size_t rows() const { return rows_; }

    Flags flags(uint64_t ability_id) const {
        const auto it = by_id_.find(ability_id);
        return it == by_id_.end() ? Flags{} : it->second;
    }

    /// The groups of a named ability, for a test. Empty when the file has no such name.
    std::optional<Flags> flags_named(const std::string& ability) const {
        const auto it = by_name_.find(ability);
        if (it == by_name_.end()) return std::nullopt;
        return it->second;
    }

private:
    static std::optional<uint64_t> parse_id(const std::string& text) {
        if (text.size() < 3 || text.rfind("0x", 0) != 0) return std::nullopt;
        uint64_t value = 0;
        const char* const end = text.data() + text.size();
        const auto result = std::from_chars(text.data() + 2, end, value, 16);
        if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
        return value;
    }

    std::unordered_map<uint64_t, Flags> by_id_;
    std::unordered_map<std::string, Flags> by_name_;
    size_t rows_ = 0;
    std::string problem_;
};

}  // namespace aoc::abilities
