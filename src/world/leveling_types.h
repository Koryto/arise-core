#pragma once
// The clocks the game runs on (docs/experience-progress.md).
//
// Adventuring is one of them; every weapon and every profession has its own,
// and each is a `FLevelingTypeDefRecordBase` in the design data.
// `design generator export` writes them to `leveling-types.json`:
// the cumulative experience of each level, the level the type stops at, and
// the skill points each level hands out -- with the kind of point, because a
// point is not a point. Adventuring gives one `Combat_Archetype` and one
// `Combat_Stamina` per level, a weapon one `Combat_Weapon`.
//
// The catalog is read-only design data; what a character has earned on each
// clock is game state and lives on the character.
#include "world/experience.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

// One kind of skill point a level hands out.
struct SkillPointGrant {
    uint64_t type = 0;   // the skill point type record, the FastMap's key
    std::string name;    // "Combat_Archetype", "Combat_Weapon", ...
    int quantity = 0;
};

struct LevelingType {
    uint64_t id = 0;
    uint64_t type_id = 0;
    std::string name;          // the record name, "Adventuring" or "Weapon_1H_Scepter"
    // EExperienceType (client type layout): Crafting=4,
    // Gathering=5, Processing=6 are the 22 professions this catalog exposes
    // through professions(); every other value (Adventuring, a weapon's, ...)
    // is some other kind of leveling type.
    int experience_type = 0;
    int level_cap = 0;         // LevelCapOverride, 0 when the curve alone decides
    // Its place in leveling-types.json's list, from 0: what the experience
    // map's stable replication id is made of (docs/crafting.md C4).
    uint32_t ordinal = 0;
    std::shared_ptr<const ExperienceCurve> curve; // null when the record embeds none
    bool profession() const { return experience_type == 4 || experience_type == 5 || experience_type == 6; }
    // A weapon's clock (EExperienceType Weapon = 9): the 22 Weapon* records,
    // which share one curve.
    bool weapon() const { return experience_type == 9; }
    // Past LevelCapOverride: a level the client's own record stops short of
    // -- Adventuring's is 25, while this server's Adventuring curve runs to
    // 50 (docs/experience-progress.md) -- so retail never names it. A type
    // without a cap (0) is never past it.
    bool past_cap(uint32_t level) const { return level_cap > 0 && level > static_cast<uint32_t>(level_cap); }
    // Index 0 is the level a character starts at and hands out nothing; every
    // further index is what reaching that level gives.
    std::vector<std::vector<SkillPointGrant>> per_level;
    // PartyExperienceMultCurve from CacheDB FLevelingTypeDefRecord: sorted (party_size, multiplier) keys.
    std::vector<std::pair<int, double>> party_experience_multiplier;
    // ExperienceLevelDisparityMultCurve from the same record (design generator --tables 177, CL439850): sorted (levels, multiplier)
    // keys. Adventuring and the weapons: 1.0 up to 5 levels, then 0.8, 0.6, 0.4, 0.2, and 0.0 from 10; the professions author none.
    std::vector<std::pair<int, double>> experience_level_disparity_multiplier;

    // The level `total` experience reaches, clamped to the cap and to the
    // curve. A type without a curve stays at its first level.
    uint32_t level_for(int64_t total) const;
    // Everything a character of this level has been handed on this clock, by
    // skill point type. Level 1 has been handed nothing yet.
    std::map<uint64_t, int> skill_points_at(uint32_t level) const;
    // Retail PartyExperienceMultCurve evaluated at `party_size` (clamped at ends, 1.0 if unauthored).
    double party_multiplier(int64_t party_size) const;
    // Retail ExperienceLevelDisparityMultCurve at `levels_below` (clamped at ends, 1.0 if unauthored). What the server reads as
    // its input (how far a party payee stands below the party's highest payee) is INFERRED, docs/anticheat.md section 9.
    double disparity_multiplier(int64_t levels_below) const;
};

// One tier of FCertificationLevelRecord (type 0xf306f764a70229c,
// design/profession-certifications.json): Novice through Grandmaster, the
// same five tiers for every profession. What stage 1 needs -- the guid to
// send, which tier is the starting one, the tier's own name (so
// AOC_CERT_OVERRIDE can resolve "Apprentice" against the loaded catalog
// rather than a second, hardcoded table) -- plus min_level, the level a
// profession's own curve puts the tier at (Apprentice 10, Journeyman 20,
// ...): the floor AOC_CERT_OVERRIDE's replicated XP uses
// (effective_leveling_experience(), game_server_gathering.inl) so a
// gear/recipe check reading the profession's XP agrees with the tier the
// certification send already reports. max_level is the last level the tier
// spans (Novice 10, Apprentice 20, ... Grandmaster 50): what caps a
// profession's XP (LevelingCatalog::experience_cap, docs/crafting.md C4).
struct CertificationRecord {
    uint64_t id = 0;
    int tier = 0;
    int min_level = 0; // design/profession-certifications.json "min_level"
    std::string name; // "Novice".."Grandmaster" (design/profession-certifications.json "name")
    int max_level = 0; // design/profession-certifications.json "max_level"
    // FCertificationLevelRecordBase HasMaximumAllowable/MaximumAllowable
    // (client type layout): how many professions a
    // character may hold at this tier or above; none where HasMax is 0 (Novice).
    // UNVERIFIED: the field is a bare count, "at this tier or above" (cumulative) is an assumption
    // (features/professions/data/certification_rules.h).
    std::optional<int> maximum_allowable; // design/profession-certifications.json "maximum_allowable"
};

class LevelingCatalog {
public:
    static LevelingCatalog load(const std::filesystem::path& path);

    // The certification tier records -- Novice through Grandmaster
    // (design/profession-certifications.json), read from the client's own
    // FCertificationLevelRecord table. Separate from `load` because it is a
    // different export, not part of leveling-types.json.
    void load_certifications(const std::filesystem::path& path);

    // The real per-profession curves (design/profession-level-curves.json,
    // docs/experience-progress.md "Profession levels"): every
    // LevelingTypeDef's own `experience_thresholds` is empty in the export
    // (`StandardGatherableTemplate`/`StandardRecipeTemplate` embed none, the
    // record instead points a running client at an external UCurveFloat
    // asset, +0xF0) -- this reads that asset's keys back, live, and gives
    // every profession the curve of its own category: Crafting=4,
    // Gathering=5, Processing=6 (`LevelingType::experience_type`), one
    // shared curve object per category since every profession in it is
    // 400*L^2 the same way. Replaces `type.curve` on both `types_` and the
    // `professions_` copy pushed by `load` above -- the two are separate
    // vectors of the same records. A category the file does not carry, or
    // whose keys fail `ExperienceCurve`'s invariants, leaves that
    // category's professions with no curve, the same as before this call.
    // Returns how many professions ended up with a curve, so the caller can
    // tell a full load from a missing file or an empty/rejected export.
    size_t load_profession_curves(const std::filesystem::path& path);
    const std::vector<CertificationRecord>& certifications() const { return certifications_; }
    // The tier every profession starts at (Novice, tier 0): what a character
    // holds without a player.character_certifications row.
    uint64_t starting_certification() const;
    // The tier a certification guid names (docs/gathering-wire.md
    // "Certification gate" table): a gathering interaction's own
    // `certification_id` resolves through this both for the gate (is the
    // player's tier high enough) and for `GetSourceCertificationTier`'s
    // "recipeCert" in the XP formulas (docs/gathering-wire.md "Loot roll") --
    // the interaction's own tier, not the player's. Unresolved when the
    // certifications export was not loaded, or the guid is not one of its
    // five tiers.
    std::optional<int> tier_of(uint64_t certification_id) const {
        for (const auto& record : certifications_) if (record.id == certification_id) return record.tier;
        return std::nullopt;
    }
    // The min_level a certification guid names -- what
    // `effective_leveling_experience()` (game_server_gathering.inl) turns
    // into an XP floor through the profession's own curve. Unresolved the
    // same cases `tier_of` is.
    std::optional<int> min_level_of(uint64_t certification_id) const {
        for (const auto& record : certifications_) if (record.id == certification_id) return record.min_level;
        return std::nullopt;
    }
    const CertificationRecord* certification(uint64_t id) const {
        for (const auto& record : certifications_)
            if (record.id == id) return &record;
        return nullptr;
    }
    // The most XP a profession holds at a certification (docs/crafting.md C4;
    // the xp verifier's rule, design generator
    // "cap"): one short of the level past the tier's max_level on the
    // profession's own curve -- 400 * (max_level + 1)^2 - 1: Novice 48,399,
    // Apprentice 176,399, Journeyman 384,399, Master 672,399 -- and the
    // curve's top, 1,000,000, at Grandmaster, whose max_level is the curve's
    // last. Retail holds Herbalist 48,399 at Novice, Fishing 384,399 at
    // Journeyman, Metalworker 1,000,000 at Grandmaster (tank pkt3152).
    // Nothing when the type has no curve or the certification is not known.
    std::optional<int64_t> experience_cap(const LevelingType& type, uint64_t certification_id) const {
        const auto* record = certification(certification_id);
        if (!record || !type.curve || record->max_level < 1) return std::nullopt;
        const auto past = static_cast<uint32_t>(record->max_level) + 1;
        if (past <= type.curve->max_level()) return type.curve->minimum_for(past) - 1;
        return type.curve->minimum_for(type.curve->max_level());
    }

    bool empty() const { return types_.empty(); }
    size_t size() const { return types_.size(); }
    const std::vector<LevelingType>& types() const { return types_; }
    const std::vector<LevelingType>& professions() const { return professions_; }

    const LevelingType* find(uint64_t id) const;
    const LevelingType* find_by_name(std::string_view name) const;
    /// Retail Adventuring PartyExperienceMultCurve at `party_size` (1.0 when unauthored or <= 1).
    double party_experience_multiplier(int64_t party_size) const {
        if (party_size <= 1) return 1.0;
        const auto* adventuring = find_by_name("Adventuring");
        return adventuring ? adventuring->party_multiplier(party_size) : 1.0;
    }
    /// Retail Adventuring ExperienceLevelDisparityMultCurve at `levels_below` (1.0 when unauthored or <= 0).
    double level_disparity_multiplier(int64_t levels_below) const {
        if (levels_below <= 0) return 1.0;
        const auto* adventuring = find_by_name("Adventuring");
        return adventuring ? adventuring->disparity_multiplier(levels_below) : 1.0;
    }
    std::string point_name(uint64_t skill_point_type) const {
        const auto it = point_names_.find(skill_point_type);
        return it == point_names_.end() ? std::string{} : it->second;
    }
    /// The points of one kind ("Combat_Weapon") a clock has handed out by
    /// `level`; a weapon at level 1 has none, at level 25 it has 24.
    int points_at(uint64_t leveling_type, uint32_t level, std::string_view point_type) const {
        const auto* type = find(leveling_type);
        if (!type) return 0;
        int total = 0;
        for (const auto& [kind, count] : type->skill_points_at(level))
            if (point_name(kind) == point_type) total += count;
        return total;
    }
    /// The experience that puts a clock at `level` (clamped to its cap); 0 when it has no curve.
    int64_t experience_for_level(uint64_t leveling_type, uint32_t level) const {
        const auto* type = find(leveling_type);
        if (!type || !type->curve) return 0;
        const auto highest = type->level_cap > 0 ? static_cast<uint32_t>(type->level_cap) : type->curve->max_level();
        return type->curve->minimum_for(std::clamp<uint32_t>(level, 1, std::min(highest, type->curve->max_level())));
    }

    /// A type's name as a player reads it: "Weaver" for
    /// LevelingTypeDef_Weaver, the record name otherwise.
    static std::string short_name(const LevelingType& type) {
        constexpr std::string_view kPrefix = "LevelingTypeDef_";
        return type.name.rfind(kPrefix, 0) == 0 ? type.name.substr(kPrefix.size()) : type.name;
    }
    /// The professions a game master names (`!profxp weaver`,
    /// docs/crafting.md C4): the one whose short name is the word, case and
    /// punctuation aside, else every one whose short name begins with it.
    std::vector<const LevelingType*> professions_named(std::string_view word) const {
        const auto key = [](std::string_view text) {
            std::string out;
            for (const char c : text)
                if (std::isalnum(static_cast<unsigned char>(c)))
                    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            return out;
        };
        const auto wanted = key(word);
        std::vector<const LevelingType*> out;
        if (wanted.empty()) return out;
        for (const auto& type : professions_)
            if (key(short_name(type)) == wanted) return {find(type.id)};
        for (const auto& type : professions_)
            if (key(short_name(type)).rfind(wanted, 0) == 0) out.push_back(find(type.id));
        return out;
    }

private:
    static uint64_t identifier(const nlohmann::json& entry, const char* field) {
        const auto text = entry.value(field, std::string{});
        return text.empty() ? 0 : std::stoull(text, nullptr, 0);
    }
    std::vector<LevelingType> types_;
    std::vector<LevelingType> professions_;
    std::vector<CertificationRecord> certifications_;
    std::map<uint64_t, std::string> point_names_;
};

// The XP floor a certification tier puts under a profession's replicated
// total, through that profession's own curve: `certification_id`'s
// min_level (design/profession-certifications.json -- Apprentice 10,
// Journeyman 20, ...) read back off `profession.curve`
// (design/profession-level-curves.json). What `effective_leveling_
// experience()` (game_server_gathering.inl, next to `effective_
// certification()`) sends under AOC_CERT_OVERRIDE instead of the real,
// stored total -- this function only computes the number, it never reads
// or writes a character's own XP. 0 when the profession has no curve, the
// certification id does not resolve, or resolves outside the curve's own
// range (the curve invariant rules that out for every real record, but a
// mismatched export should floor at nothing rather than throw). Free and
// state-free like `parse_certification_overrides`, so it stays testable
// without a running game_server.
int64_t leveling_experience_floor(const LevelingType& profession, const LevelingCatalog& catalog,
                                  uint64_t certification_id);

// The level a clock's level-up effect names (BroadcastPlayLevelUpEffects,
// docs/crafting.md C4): `after` when it is higher than `before` -- the last
// level, when one change crosses several (R18) -- and nothing for the same
// or a lower level (a level lost to a GM set or to debt plays nothing).
inline std::optional<uint32_t> level_rise(uint32_t before, uint32_t after) {
    return after > before ? std::optional<uint32_t>(after) : std::nullopt;
}

namespace detail {
std::string lower(std::string_view value);
std::string_view trim(std::string_view value);
// A profession name, lowercased and with a leading "LevelingTypeDef_"
// stripped if present -- so "LevelingTypeDef_Miner" and "Miner" compare
// equal (design/leveling-types.json's "name" always carries the prefix).
std::string leveling_type_key(std::string_view name);
}

// A guid this tier's name resolves through the loaded catalog, matched
// case-insensitively against `certifications()`'s own "name"
// (design/profession-certifications.json -- Novice through Grandmaster, the
// same five for every profession, see CertificationRecord above). Every real
// caller has called `load_certifications` first, so the catalog always
// carries names; there is no fixed-table fallback for one that does not.
std::optional<uint64_t> resolve_certification_tier(const LevelingCatalog& catalog, std::string_view tier_text);

// What AOC_CERT_OVERRIDE's parse produces: `effective_certification()`
// (game_server_gathering.inl) does one lookup into `overrides` by leveling
// type id, and logs `skipped` itself -- this header takes no logging
// dependency so it stays testable without spdlog.
struct CertificationOverrideResult {
    std::map<uint64_t, uint64_t> overrides; // leveling_type_id -> certification guid
    std::vector<std::string> skipped;       // one entry per pair that failed to resolve
};

// AOC_CERT_OVERRIDE (config/dev_settings.h): a TEST-ONLY switch that reports
// a higher certification tier than the Novice every character actually
// holds, so a live test can equip higher-tier artisan gear without real
// promotion (docs/gathering-wire.md "Certification gate"). Comma-separated
// "Profession:Tier" pairs, e.g. "LevelingTypeDef_Miner:Apprentice" or the
// short form "Miner:Apprentice" (`detail::leveling_type_key` strips the
// LevelingTypeDef_ prefix on either side before comparing) -- profession
// names are `LevelingType::name` (design/leveling-types.json "name",
// matched against `catalog.professions()`), tier names resolve through
// `resolve_certification_tier`. Both sides of a pair and the pair itself are
// trimmed of surrounding whitespace; both sides match case-insensitively.
// An unresolved profession or tier is recorded in `skipped` and that pair is
// dropped; the rest of the string still parses. Empty text is an empty map.
CertificationOverrideResult parse_certification_overrides(std::string_view text, const LevelingCatalog& catalog);

// The tier a profession reports: an AOC_CERT_OVERRIDE pair first, else `stored` (the guid the character holds
// above Novice, player.character_certifications; 0 when it has no row), else the starting tier.
// `effective_certification()` (game_server_gathering.inl) is this with the character's own row.
inline uint64_t resolve_certification(const CertificationOverrideResult& overrides, uint64_t stored,
                                      const LevelingCatalog& catalog, uint64_t leveling_type_id) {
    const auto it = overrides.overrides.find(leveling_type_id);
    if (it != overrides.overrides.end()) return it->second;
    return stored ? stored : catalog.starting_certification();
}
}
