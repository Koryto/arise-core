#pragma once
// Gear set bonuses from design/set-bonuses.json, generated from the retail
// archive (SetBonus.json, Item.json, Effect.json, StatTypeDef.json). A set
// is counted from equipped pieces. Stats and effects apply at every recorded
// threshold the piece count has reached, and drop off as soon as the count
// falls below it.
//
// The rarity a threshold of k pieces reads is the k-th highest rarity among
// the set's worn pieces: the best rarity at least k of them reach. That is
// the client's own rule for both halves -- its stat bonuses (protocol-ref,
// called by APlayerCharacter::UpdateStatsForEquipmentChange protocol-ref) and
// its effect bonuses (protocol-ref, the tooltip's) count the pieces from
// Artifact down and fire each threshold at the rarity where the running
// count first reaches it -- and what retail's server held: a cleric in 6 Rare
// and 2 Uncommon heavy pieces stood in ArmorType_Heavy_3 (the lowest piece
// would give _2), with 4 Rare and 1 Uncommon Finesse pieces in
// ArmorType_Finesse_2 (docs/inventory-domain.md, "Set bonuses"). The lowest
// rarity among the pieces, the rule before, is kept behind
// AOC_SET_BONUS_TIER=lowest (`TierRule::Lowest`).

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::items {

// EItemRarity has Common..Artifact = 0..6, cCount = 7
// (client type layout).
inline constexpr uint8_t kRarityCount = 7;

class SetBonusCatalog {
public:
    struct StatGrant {
        uint64_t stat_id = 0;
        float value = 0;
    };
    struct EffectGrant {
        uint64_t effect_id = 0;
    };
    struct Active {
        std::vector<StatGrant> stats;
        std::vector<EffectGrant> effects;
    };
    // One equipped piece's membership. An item in two sets is two pieces.
    struct Piece {
        uint64_t set_id = 0;
        uint8_t rarity = 0;
    };

    // Which rarity a threshold reads (the file comment above): retail's k-th highest, or the lowest worn piece.
    enum class TierRule { KthHighest, Lowest };

    SetBonusCatalog() = default;
    // Missing file yields an empty catalog. A present but malformed file throws.
    static SetBonusCatalog load(const std::filesystem::path& design_directory);

    Active evaluate(const std::vector<Piece>& pieces) const;
    std::vector<uint64_t> sets_for_item(uint64_t item_id) const;
    /// Maps a higher-rarity tiered set-bonus effect id (e.g. `ArmorType_Medium_6`) to the Common
    /// (`min_rarity == 0`) effect id in the same set threshold, or returns `effect_id` unchanged if none.
    uint64_t common_effect_for(uint64_t effect_id) const;

    // The server sets it once, from AOC_SET_BONUS_TIER, before any EquipmentService reads the catalog
    // (GameServer::design_catalogs). KthHighest unless told otherwise.
    void set_tier_rule(TierRule rule) { tier_rule_ = rule; }
    TierRule tier_rule() const { return tier_rule_; }

private:
    struct StatBonus {
        uint64_t stat_id = 0;
        float values[kRarityCount]{};
        bool present[kRarityCount]{};
    };
    struct EffectBonus {
        uint64_t effect_id = 0;
        uint8_t min_rarity = 0;
        uint8_t max_rarity = kRarityCount - 1;
    };
    struct Threshold {
        int pieces = 0;
        std::vector<StatBonus> stats;
        std::vector<EffectBonus> effects;
    };
    struct Set {
        uint64_t id = 0;
        std::vector<Threshold> thresholds;
    };

    std::unordered_map<uint64_t, Set> sets_;
    std::unordered_map<uint64_t, std::vector<uint64_t>> membership_;
    std::unordered_map<uint64_t, uint64_t> common_effect_by_id_;
    TierRule tier_rule_ = TierRule::KthHighest;
};

}  // namespace aoc::items
