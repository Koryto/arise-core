#pragma once
// design/fishing.json (schema "fishing/1", design generator, docs/fishing.md "Design data"): what
// AFK fishing needs that no other design file holds in one place --
//
//   * the 11 fishing interactions (design/gathering-records.json, profession Fishing, tool slot 35), each with its
//     region and water and its DurabilityLossFormula, which the gathering catalog does not keep;
//   * the five regions (Riverlands, Sandsquall, Turquoise Sea, Jundark, Anvils), their Lakes and Rivers
//     interactions and, for the docs and the tests, their five tier tables -- the server rolls
//     design/gathering-records.json through GatheringRoll, never this copy;
//   * the region of every ZOI the client's area map paints (design/creature-zones.json), by its name
//     (Verra_JUN_Node_Wildport -> JUN), two by hand and the open sea as OCEAN;
//   * the 15 fishing rods and the certification tier each one answers GetEquipmentCertificationTier with
//     (CacheDB FItemRecordBase.RequiredCertificationLevelId; the name rule only where CacheDB was not read);
//   * Economy_FishingCast's montage sections, its reel (cast_end) and its four conditional branches, verbatim.
//
// Region instead of water is INFERRED (docs/fishing.md "Where"): retail picks the interaction from the
// AWaterVolume the lure lands in, level data this server does not have.
#include "world/fishing/fishing_ids.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world::fishing {

struct FishingInteraction {
    uint64_t id = 0;
    std::string name;            // "Fish_Jundark_Lakes_T1"
    std::string region;          // "JUN"; empty for FishingTest 2
    std::string water;           // "Lakes" | "Rivers"; empty for FishingTest 2
    uint64_t reward_table_id = 0;
    double base_duration = 0;
    std::string duration_formula, durability_loss_formula;
    uint64_t certification_id = 0;
    int tool_slot = 0;
};

struct FishingCatch {                       // one weighted entry of a tier table
    double weight = 0;
    bool nothing = false;                   // the designer's 0x0 slot: no fish
    std::string table;
    uint64_t table_id = 0;
    std::vector<std::pair<uint64_t, std::string>> items;   // (item id, name)
};
struct FishingTier {
    std::string table;
    uint64_t table_id = 0;
    std::optional<int> certification_at_least, rod_tier;
    std::vector<FishingCatch> entries;
};
struct FishingRegion {
    std::string code, name;
    uint64_t lakes = 0, rivers = 0, interaction = 0;
    bool lakes_rivers_same_table = false;
    std::vector<FishingTier> tiers;
};

struct FishingRod {
    uint64_t item_id = 0;
    std::string name, display_name;
    int level = 0;
    int certification_tier = 0;
    double sport_power = 0;
    bool tier_from_cachedb = false;
    std::vector<double> max_durability;     // by rarity, 14 entries (MaxDurability's rarity_min_max)
};

struct FishingZoi {
    uint64_t id = 0;
    std::string name;     // empty where design/zois.json names none
    std::string region;   // RVR SAN TUR JUN ANV OCEAN; empty: no region
    std::string why;
};

struct FishingCondition {
    std::string record, name, expression, anim_branch, anim_branch_name, section;
};

class FishingCatalog {
public:
    /// Throws std::runtime_error on a missing file, a schema other than "fishing/1" or a malformed record.
    static FishingCatalog load(const std::filesystem::path& file);
    static FishingCatalog parse(const nlohmann::json& document);

    bool empty() const { return interactions_.empty(); }
    size_t interaction_count() const { return interactions_.size(); }
    size_t region_count() const { return regions_.size(); }
    size_t zoi_count() const { return zois_.size(); }
    size_t rod_count() const { return rods_.size(); }

    const FishingInteraction* interaction(uint64_t id) const;
    /// The region's interaction for this water ("Lakes" or "Rivers"); the other water when the region has only one.
    const FishingInteraction* interaction_for(std::string_view region, std::string_view water) const;
    const FishingRegion* region(std::string_view code) const;
    const std::map<std::string, FishingRegion>& regions() const { return regions_; }
    /// "JUN" -> "Jundark"; the code itself when the catalog does not know it.
    std::string region_name(std::string_view code) const;
    /// nullptr: a ZOI the generator did not see (not painted by the area map).
    const FishingZoi* zoi(uint64_t zoi_id) const;
    const FishingRod* rod(uint64_t item_id) const;
    const std::vector<FishingRod>& rods() const { return rods_; }
    /// The name rule the generator falls back on: "_Pole_T<n>" -> n - 1, anything else 0 (Novice).
    static int tier_from_name(std::string_view rod_name);

    /// A montage section's time ("LoopEnd" 11.166666...), as the float the wire carries. Throws when unknown.
    float section(std::string_view name) const;
    bool has_section(std::string_view name) const { return sections_.count(std::string(name)) != 0; }
    double reel_seconds() const { return reel_seconds_; }
    uint64_t ability_id() const { return ability_id_; }
    uint64_t buff_effect_id() const { return buff_effect_id_; }
    const std::string& buff_name() const { return buff_name_; }
    const std::string& montage() const { return montage_; }
    /// "loop_complete", "cancel", "cast_fail", "durability_cancel" -- empty when CacheDB was never read.
    const std::map<std::string, FishingCondition>& conditions() const { return conditions_; }
    /// The two montage variants' requirements, in record order (from the start; AbilityEnd).
    const std::vector<std::pair<std::string, std::string>>& montage_variants() const { return variants_; }
    const std::string& source() const { return source_; }

private:
    std::map<uint64_t, FishingInteraction> interactions_;
    std::map<std::string, FishingRegion> regions_;
    std::map<uint64_t, FishingZoi> zois_;
    std::vector<FishingRod> rods_;
    std::map<uint64_t, size_t> rod_index_;
    std::map<std::string, double> sections_;
    std::map<std::string, FishingCondition> conditions_;
    std::vector<std::pair<std::string, std::string>> variants_;
    double reel_seconds_ = 0;
    uint64_t ability_id_ = 0, buff_effect_id_ = 0;
    std::string buff_name_, montage_, source_;
};

}  // namespace aoc::world::fishing
