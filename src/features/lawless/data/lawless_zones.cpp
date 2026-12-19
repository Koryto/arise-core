#include "features/lawless/data/lawless_zones.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace aoc::lawless {

namespace {
using Json = nlohmann::json;

// Lawless_Buff: design/effect-records.json:24351 (stat mods Lawless_XP and Lawless_Luck, infinite_duration, persists_through_death).
// It is how a row of the file that is not a lawless zone is told from one: Narrative_Benchmark_ZOI names another effect.
constexpr uint64_t kLawlessBuff = 0x5429e7f902250000ULL;

// The availability expression that holds for everyone: the ocean, the five TUR rows, SAN and ANV write it (docs/lawless-zones.md
// section 1). The gated rows write an empty one.
constexpr const char* kAlwaysExpression = "true";

[[noreturn]] void malformed(const std::string& what) { throw std::runtime_error("zoi-entry-rules.json: " + what); }

// "0x5429e7f902250000": a nonzero record id, the way the design records write theirs.
uint64_t record_id(const Json& value) {
    if (!value.is_string()) malformed("an id is not a string");
    const std::string& text = value.get_ref<const std::string&>();
    std::string_view digits = text;
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits.remove_prefix(2);
    uint64_t found = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), found, 16);
    if (error != std::errc{} || end != digits.data() + digits.size() || found == 0)
        malformed("\"" + text + "\" is not a record id");
    return found;
}

bool boolean(const Json& value, const std::string& what) {
    if (!value.is_boolean()) malformed(what + " is not a boolean");
    return value.get<bool>();
}

const Json& list(const Json& value, const std::string& what) {
    if (!value.is_array()) malformed(what + " is not a list");
    return value;
}

// An effect applies to everyone inside when its list's expression is `true` and the entry asks for no alignment, no complete set of
// them and no organisation.
bool unconditional(const Json& expression, const Json& effect) {
    if (!expression.is_string()) malformed("an availability_expression is not a string");
    return expression.get_ref<const std::string&>() == kAlwaysExpression &&
           list(effect.at("required_alignments"), "required_alignments").empty() &&
           !boolean(effect.at("require_all_alignments"), "require_all_alignments") &&
           !boolean(effect.at("require_org_affiliation"), "require_org_affiliation");
}

}  // namespace

LawlessZoneCatalog LawlessZoneCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    std::stringstream text;
    text << file.rdbuf();
    return from_json(text.str());
}

LawlessZoneCatalog LawlessZoneCatalog::from_json(const std::string& text) {
    LawlessZoneCatalog catalog;
    try {
        const auto document = Json::parse(text);
        std::set<uint64_t> seen;
        for (const auto& row : list(document.at("zois"), "\"zois\"")) {
            LawlessZone zone;
            zone.zoi_id = record_id(row.at("zoi_id"));
            if (!row.at("name").is_string()) malformed("a name is not a string");
            zone.name = row.at("name").get<std::string>();
            if (!seen.insert(zone.zoi_id).second) malformed(zone.name + ": its ZOI id occurs twice");
            for (const auto& alignment : list(row.at("alignments_assigned_upon_entering"), zone.name + ": its alignments"))
                zone.alignments.push_back(record_id(alignment.at("alignment_id")));
            bool names_lawless_buff = false;
            for (const auto& group : list(row.at("actor_effects"), zone.name + ": its actor_effects")) {
                const auto& expression = group.at("availability_expression");
                for (const auto& effect : list(group.at("effects"), zone.name + ": its effects")) {
                    const uint64_t effect_id = record_id(effect.at("effect_id"));
                    names_lawless_buff = names_lawless_buff || effect_id == kLawlessBuff;
                    if (unconditional(expression, effect)) zone.unconditional_effects.push_back(effect_id);
                }
            }
            if (zone.alignments.empty() && !names_lawless_buff) continue;
            catalog.zones_.push_back(std::move(zone));
        }
    } catch (const Json::exception& error) {
        malformed(error.what());
    }
    return catalog;
}

const LawlessZone* LawlessZoneCatalog::find(uint64_t zoi_id) const {
    const auto found = std::find_if(zones_.begin(), zones_.end(), [&](const LawlessZone& zone) { return zone.zoi_id == zoi_id; });
    return found == zones_.end() ? nullptr : &*found;
}

}  // namespace aoc::lawless
