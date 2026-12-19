// Holds the bodies moved out of leveling_types.h.
// The header's own file comment explains the thing.
#include "world/leveling_types.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

uint32_t LevelingType::level_for(int64_t total) const {
        if (!curve) return 1;
        auto level = curve->level_for(total);
        const auto highest = level_cap > 0 ? static_cast<uint32_t>(level_cap)
                                           : curve->max_level();
        return std::min(level, highest);
}

std::map<uint64_t, int> LevelingType::skill_points_at(uint32_t level) const {
        std::map<uint64_t, int> points;
        for (uint32_t index = 1; index < per_level.size() && index < level; ++index)
            for (const auto& grant : per_level[index]) points[grant.type] += grant.quantity;
        return points;
}

namespace {
// A linear FRichCurve of integer keys at `x`: clamped at both ends, 1.0 when the record authors none.
double curve_at(const std::vector<std::pair<int, double>>& keys, int64_t x) {
        if (keys.empty()) return 1.0;
        if (x <= keys.front().first) return keys.front().second;
        if (x >= keys.back().first) return keys.back().second;
        for (size_t i = 1; i < keys.size(); ++i) {
            const auto [x0, y0] = keys[i - 1];
            const auto [x1, y1] = keys[i];
            if (x == x1) return y1;
            if (x < x1 && x1 > x0) {
                const double t = static_cast<double>(x - x0) / static_cast<double>(x1 - x0);
                return y0 + (y1 - y0) * t;
            }
        }
        return keys.back().second;
}

std::vector<std::pair<int, double>> curve_keys(const nlohmann::json& entry, const char* field) {
        std::vector<std::pair<int, double>> keys;
        for (const auto& pair : entry.value(field, nlohmann::json::array()))
            if (pair.is_array() && pair.size() == 2) keys.emplace_back(pair[0].get<int>(), pair[1].get<double>());
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return keys;
}
}  // namespace

double LevelingType::party_multiplier(int64_t party_size) const { return curve_at(party_experience_multiplier, party_size); }

double LevelingType::disparity_multiplier(int64_t levels_below) const {
        return curve_at(experience_level_disparity_multiplier, levels_below);
}

LevelingCatalog LevelingCatalog::load(const std::filesystem::path& path) {
        LevelingCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("skill_point_types", nlohmann::json::array())) {
            const auto id = identifier(entry, "skill_point_type_id");
            if (id) catalog.point_names_[id] = entry.value("name", std::string{});
        }
        uint32_t ordinal = 0;
        for (const auto& entry : document.value("leveling_types", nlohmann::json::array())) {
            LevelingType type;
            type.ordinal = ordinal++;
            type.id = identifier(entry, "leveling_type_id");
            if (!type.id) continue;
            type.type_id = identifier(entry, "type_id");
            type.name = entry.value("name", std::string{});
            type.experience_type = entry.value("experience_type", 0);
            type.level_cap = entry.value("level_cap_override", 0);
            std::vector<int64_t> thresholds;
            for (const auto& threshold : entry.value("experience_thresholds", nlohmann::json::array()))
                thresholds.push_back(threshold.get<int64_t>());
            // A curve has to start at zero and rise; a record that embeds none
            // (the professions use a shared template) simply has no curve.
            if (thresholds.size() > 1) {
                try { type.curve = std::make_shared<const ExperienceCurve>(std::move(thresholds)); }
                catch (const std::invalid_argument&) { type.curve.reset(); }
            }
            for (const auto& level : entry.value("skill_points_per_level", nlohmann::json::array())) {
                std::vector<SkillPointGrant> grants;
                for (const auto& container : level) {
                    SkillPointGrant grant;
                    grant.type = identifier(container, "skill_point_type_id");
                    if (!grant.type) continue;
                    grant.name = container.value("name", std::string{});
                    grant.quantity = container.value("quantity", 0);
                    grants.push_back(std::move(grant));
                }
                type.per_level.push_back(std::move(grants));
            }
            type.party_experience_multiplier = curve_keys(entry, "party_experience_multiplier");
            type.experience_level_disparity_multiplier = curve_keys(entry, "experience_level_disparity_multiplier");
            catalog.types_.push_back(std::move(type));
        }
        std::sort(catalog.types_.begin(), catalog.types_.end(),
                  [](const auto& left, const auto& right) { return left.name < right.name; });
        // Crafting/Gathering/Processing: the 22 professions, each with its
        // own LevelingCertificationsFastMap entry (docs/gathering-wire.md
        // "Certification gate"). Order here need not match retail's --
        // FastArray items are keyed by leveling type guid, not position.
        for (const auto& type : catalog.types_)
            if (type.profession()) catalog.professions_.push_back(type);
        return catalog;
}

void LevelingCatalog::load_certifications(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("certifications", nlohmann::json::array())) {
            CertificationRecord record;
            record.id = identifier(entry, "certification_id");
            if (!record.id) continue;
            record.tier = entry.value("tier", 0);
            record.min_level = entry.value("min_level", 0);
            record.name = entry.value("name", std::string{});
            record.max_level = entry.value("max_level", 0);
            if (entry.contains("maximum_allowable") && entry["maximum_allowable"].is_number_integer())
                record.maximum_allowable = entry["maximum_allowable"].get<int>();
            certifications_.push_back(std::move(record));
        }
}

size_t LevelingCatalog::load_profession_curves(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        static constexpr std::pair<int, const char*> kCategories[] = {
            {4, "CraftingLevelUpCurve"}, {5, "GatheringLevelUpCurve"}, {6, "ProcessingLevelUpCurve"},
        };
        std::map<int, std::shared_ptr<const ExperienceCurve>> curves;
        const auto document_curves = document.value("curves", nlohmann::json::object());
        for (const auto& [experience_type, key] : kCategories) {
            const auto entry = document_curves.find(key);
            if (entry == document_curves.end()) continue;
            std::vector<std::pair<int64_t, int64_t>> levels; // (level, cumulative XP)
            for (const auto& pair : entry->value("keys", nlohmann::json::array())) {
                if (!pair.is_array() || pair.size() != 2) continue;
                levels.emplace_back(pair[0].get<int64_t>(), pair[1].get<int64_t>());
            }
            std::sort(levels.begin(), levels.end());
            std::vector<int64_t> thresholds;
            thresholds.reserve(levels.size());
            for (const auto& [level, xp] : levels) { (void)level; thresholds.push_back(xp); }
            try { curves[experience_type] = std::make_shared<const ExperienceCurve>(std::move(thresholds)); }
            catch (const std::invalid_argument&) { continue; }
        }
        const auto apply = [&](std::vector<LevelingType>& list) {
            for (auto& type : list) {
                const auto it = curves.find(type.experience_type);
                if (it != curves.end()) type.curve = it->second;
            }
        };
        apply(types_);
        apply(professions_);
        size_t covered = 0;
        for (const auto& type : professions_) if (type.curve) ++covered;
        return covered;
}

uint64_t LevelingCatalog::starting_certification() const {
        for (const auto& record : certifications_)
            if (record.tier == 0) return record.id;
        return 0;
}

const LevelingType* LevelingCatalog::find(uint64_t id) const {
        const auto it = std::find_if(types_.begin(), types_.end(),
                                     [&](const auto& type) { return type.id == id; });
        return it == types_.end() ? nullptr : &*it;
}

const LevelingType* LevelingCatalog::find_by_name(std::string_view name) const {
        const auto it = std::find_if(types_.begin(), types_.end(),
                                     [&](const auto& type) { return type.name == name; });
        return it == types_.end() ? nullptr : &*it;
}

int64_t leveling_experience_floor(const LevelingType& profession, const LevelingCatalog& catalog,
                                  uint64_t certification_id) {
    if (!profession.curve) return 0;
    const auto min_level = catalog.min_level_of(certification_id);
    if (!min_level || *min_level < 1) return 0;
    try { return profession.curve->minimum_for(static_cast<uint32_t>(*min_level)); }
    catch (const std::invalid_argument&) { return 0; }
}

namespace detail {

std::string lower(std::string_view value) {
    std::string out(value);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view value) {
    const auto is_space = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!value.empty() && is_space(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && is_space(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    return value;
}

// A profession name, lowercased and with a leading "LevelingTypeDef_"
// stripped if present -- so "LevelingTypeDef_Miner" and "Miner" compare
// equal (design/leveling-types.json's "name" always carries the prefix).
std::string leveling_type_key(std::string_view name) {
    auto out = lower(name);
    static constexpr std::string_view kPrefix = "levelingtypedef_";
    if (out.compare(0, kPrefix.size(), kPrefix) == 0) out.erase(0, kPrefix.size());
    return out;
}

}  // namespace detail

std::optional<uint64_t> resolve_certification_tier(const LevelingCatalog& catalog, std::string_view tier_text) {
    const auto lowered = detail::lower(tier_text);
    for (const auto& record : catalog.certifications())
        if (detail::lower(record.name) == lowered) return record.id;
    return std::nullopt;
}

CertificationOverrideResult parse_certification_overrides(std::string_view text, const LevelingCatalog& catalog) {
    CertificationOverrideResult result;
    size_t start = 0;
    while (start <= text.size()) {
        const auto comma = text.find(',', start);
        const auto raw_pair = text.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        start = (comma == std::string_view::npos) ? text.size() + 1 : comma + 1;
        const auto pair = detail::trim(raw_pair);
        if (pair.empty()) continue;
        const auto colon = pair.find(':');
        if (colon == std::string_view::npos) {
            result.skipped.push_back("'" + std::string(pair) + "' is not Profession:Tier -- skipped");
            continue;
        }
        const auto profession_text = detail::trim(pair.substr(0, colon));
        const auto tier_text = detail::trim(pair.substr(colon + 1));
        const LevelingType* profession = nullptr;
        const auto profession_key = detail::leveling_type_key(profession_text);
        for (const auto& candidate : catalog.professions())
            if (detail::leveling_type_key(candidate.name) == profession_key) { profession = &candidate; break; }
        if (!profession) {
            result.skipped.push_back("unknown profession '" + std::string(profession_text) + "' -- skipped");
            continue;
        }
        const auto guid = resolve_certification_tier(catalog, tier_text);
        if (!guid) {
            result.skipped.push_back("unknown certification tier '" + std::string(tier_text) + "' -- skipped");
            continue;
        }
        result.overrides[profession->id] = *guid;
    }
    return result;
}

}  // namespace aoc::world
