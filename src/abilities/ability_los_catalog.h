#pragma once
// Which abilities ask line of sight when they are used: design/ability-los.json,
// read out of CacheDB by design generator (docs/creature-ai.md, "Round 2:
// line of sight").
//
// An ability record whose bCheckTargetValidity and bPerformLoSCheck are both
// set is refused at its use with CasterLostLineOfSight (28) when its caster
// cannot see its target (client protocol-ref, an uncached IsWithinLineOfSight;
// round 2's line-of-sight report). 1,316 of the 2,130 records are; of the
// abilities the creature plans throw, 162 -- Goblin_RockThrow, the archers'
// KillShot, Bear_RightSwing -- and not the goblins' swings, the wolf's bite,
// the raider's Strike or the archers' LongbowShot. What a hit asks when it
// lands is its targeting record's own (abilities/targeting_catalog.h).
//
// `load` never throws: a missing or malformed file is an empty catalog, which
// asks nothing of any use, and a `problem()`.
#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>

namespace aoc::abilities {

class AbilityLosCatalog {
public:
    static constexpr const char* kFile = "ability-los.json";

    static AbilityLosCatalog load(const std::filesystem::path& path) {
        AbilityLosCatalog catalog;
        std::ifstream input(path);
        if (!input) {
            catalog.problem_ = "no file";
            return catalog;
        }
        try {
            nlohmann::json document;
            input >> document;
            for (const auto& row : document.at("abilities")) {
                ++catalog.rows_;
                // A row whose id is not 0x<hex> is skipped, not fatal: the other rows stand.
                const auto id = parse_id(row.value("ability_id", std::string{}));
                if (!id) continue;
                if (row.value("los_at_use", false)) catalog.at_use_.insert(*id);
                if (row.value("check_target_validity", false)) catalog.check_target_validity_.insert(*id);
            }
        } catch (const std::exception& error) {
            catalog = AbilityLosCatalog{};
            catalog.problem_ = error.what();
        }
        return catalog;
    }

    /// Whether `ability_id`'s use asks its caster to see its target.
    bool at_use(uint64_t ability_id) const { return at_use_.count(ability_id) != 0; }

    /// Whether `ability_id`'s record sets bCheckTargetValidity (a Continual
    /// ability that needs a living target asks it, abilities/targeting_catalog.h).
    bool check_target_validity(uint64_t ability_id) const { return check_target_validity_.count(ability_id) != 0; }

    bool empty() const { return rows_ == 0; }
    size_t rows() const { return rows_; }
    size_t at_use_count() const { return at_use_.size(); }
    const std::string& problem() const { return problem_; }

private:
    /// "0x6308a47a5678" -> its value; nothing for any other text. Never throws.
    static std::optional<uint64_t> parse_id(const std::string& text) {
        if (text.size() < 3 || text.rfind("0x", 0) != 0) return std::nullopt;
        uint64_t value = 0;
        const char* const end = text.data() + text.size();
        const auto result = std::from_chars(text.data() + 2, end, value, 16);
        if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
        return value;
    }

    std::unordered_set<uint64_t> at_use_;
    std::unordered_set<uint64_t> check_target_validity_;
    size_t rows_ = 0;
    std::string problem_;
};

}  // namespace aoc::abilities
