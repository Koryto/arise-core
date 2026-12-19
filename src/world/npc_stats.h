#pragma once
// What a mob is made of (docs/stat-system.md).
//
// An NPC's stats are computed exactly as a character's are, from the same
// expressions, but from a different chain and a different input:
//
//   * the chain is `NPC_Base` then `NPC_Elite_Scalar` -- the elite scalar
//     applies to an ordinary mob too, because rank zero has a curve of its
//     own and a low-level offset that halves health at level one.
//   * the input is a weight per `EStatDistributionStat`, which is not design
//     data: the numbers are defaults on the NPC's own Blueprint class, read
//     out of the client into `npc-stat-distributions.json`.
//
// Verified against the retail server's own numbers: the captured ActorOpen of
// a level one `Goblin_LanguidGoblin` carries Health 72.9904 and Mana 88.4461,
// and this chain computes 72.9904 and 88.4461.
#include "stats/stat_sheet.h"
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

// What the damage formula contests against, from design/stat-definitions.json.
inline constexpr uint64_t kMagicalMitigationStat = 0x63727e7756dbULL;
inline constexpr uint64_t kPhysicalMitigationStat = 0x63727e7756d6ULL;
// `Mitigation`: the stat both of the above list first in their own
// `waterfall_base` (design/stat-definitions.json:25863-25865,
// :29040-29042), itself `multiply_stat_mods`/`multiply_compliment`,
// `value_min "0"` (:27073-27088) -- the same shape as the two built on it.
inline constexpr uint64_t kMitigationStat = 0x5429e39895a90008ULL;
// What a caster contests the mitigations with: shares of one like them (`value_max "1"`, multiplied compliments),
// so a weapon tree's `Penetration` 0.025 takes a share of 1 to 0.975 (design/stat-definitions.json).
inline constexpr uint64_t kMagicalPenetrationStat = 0x63727e7756e2ULL;
inline constexpr uint64_t kPhysicalPenetrationStat = 0x63727e7656d0ULL;

struct NpcStatDistribution {
    std::string class_name;            // the Blueprint class, "Goblin_LanguidGoblin_C"
    std::map<std::string, int> weights;
};

class NpcStatCatalog {
public:
    // The lists a mob's stats are built from, in order.
    // The lists a mob's stats are built from, in order. The scaling list is
    // the creature's own: the node guards carry an overtuned one, which is
    // what makes a guard a guard rather than a villager with a sword.
    static std::vector<std::string> chain(const std::string& scaling = "NPC_Elite_Scalar") {
        return {"NPC_Base", scaling.empty() ? "NPC_Elite_Scalar" : scaling};
    }

    static NpcStatCatalog load(const std::filesystem::path& path);

    bool empty() const { return records_.empty(); }
    size_t size() const { return records_.size(); }

    // The weights of an archetype. The roster names an archetype without the
    // Blueprint suffix ("Goblin_LanguidGoblin"), the client's class carries
    // it ("Goblin_LanguidGoblin_C"), so both spellings resolve.
    const NpcStatDistribution* find(std::string_view archetype) const;

    // A mob's maximum health, or zero when nothing is known about it -- the
    // caller then keeps whatever it had, rather than fighting a mob with no
    // health at all.
    int32_t max_health(const stats::StatDesignData& design, std::string_view archetype,
                       uint32_t level, int elite_rank = 0,
                       const std::map<std::string, int>* weights = nullptr,
                       const std::string& scaling = "NPC_Elite_Scalar") const;

    // Any stat of a mob, from the same chain and the same weights its health
    // comes from. The damage formula needs the target's mitigation, which is
    // one of these and was simply never asked for (docs/abilities.md).
    float stat(const stats::StatDesignData& design, std::string_view archetype, uint32_t level,
               uint64_t stat_id, int elite_rank = 0,
               const std::map<std::string, int>* weights = nullptr,
               const std::string& scaling = "NPC_Elite_Scalar") const {
        auto sheet = sheet_for(design, archetype, level, elite_rank, weights, scaling);
        return sheet ? sheet->value(stat_id) : 0.0f;
    }

    // What a kill by this mob is multiplied by, straight out of the game's own
    // `NPC_Base_Reward_Multiplier` (docs/abilities.md):
    //
    //   (BaseRewardMod + Clamp(HP / baseHP, 0.1, 100.0)) * RewardMod * RareSpawnMod
    //
    // `BaseRewardMod` is a curve over the elite rank and is zero at rank zero,
    // so for an ordinary mob the whole multiplier is the health term: what the
    // archetype's own MaxHealth is against the evenly weighted rank-zero
    // baseline for its level. A goblin is weighted towards Constitution and
    // MaxHealth and so lands above one; an evenly weighted villager sits just
    // over it. This is *not* one, which is what this server used to assume.
    //
    // Returns one when nothing is known about the archetype, so an unknown mob
    // still pays the plain kill curve rather than nothing at all.
    float reward_multiplier(const stats::StatDesignData& design, std::string_view archetype,
                            uint32_t level, int elite_rank = 0,
                            const std::map<std::string, int>* weights = nullptr,
                            const std::string& scaling = "NPC_Elite_Scalar",
                            const std::vector<std::string>* tags = nullptr) const;

    // The other half of what a kill pays: how much of it survives the gap
    // between the mob's level and the player's. `ExperienceDecay`
    // (design/stat-equations.json) reads
    //
    //   diff = NPCLevel - PlayerLevel
    //   diff <  0 or diff > 9 -> Experience_LevelDiff_DecayCurve(diff)
    //   diff >  0             -> max(1, TargetPlus8(PlayerLevel) * ScaleDownFrom8(diff))
    //   otherwise                1
    //
    // so a mob at the player's own level pays in full, one level below pays
    // 0.85, and it falls away to 0.05 nine levels down. This is what makes a
    // level one goblin pay 68 to a level one character and 57 to a level two
    // one, which is the pair of numbers that found it.
    static float experience_decay(const stats::StatDesignData& design, uint32_t npc_level,
                                  uint32_t player_level);

    // How much health a mob regains a second: the Health stat's own
    // RegenRate, `GetStat(GetInstigator(), HealthRegeneration)`
    // (design/stat-definitions.json), on the same chain and weights its
    // health comes from. NPC_Base's HealthRegeneration is the rating over
    // Coeff_Regen (250) times one: the x5 out-of-combat bonus is only for a
    // CharacterType of 1 to 1.15 or 4, and NPC_Base sets -1, so a mob
    // regenerates at the one rate in and out of combat (docs/creature-ai.md,
    // "Health"). A level three Goblin_Gravehide comes to 0.597 a second.
    // Zero when nothing is known about the archetype.
    float health_regen_per_second(const stats::StatDesignData& design, std::string_view archetype, uint32_t level,
                                  int elite_rank = 0, const std::map<std::string, int>* weights = nullptr,
                                  const std::string& scaling = "NPC_Elite_Scalar") const {
        auto sheet = sheet_for(design, archetype, level, elite_rank, weights, scaling);
        if (!sheet) return 0.0f;
        const float rate = sheet->regen_rate(kHealthStat);
        return rate > 0 && rate < 1e9f ? rate : 0.0f;
    }

    // The whole sheet, for a caller that reads several of its stats: a
    // creature's loot tables ask its MaxHealth and NPC_RewardMod through
    // `GetStat(GetOwner(), ...)` (items/creature_loot.h). Nothing when the
    // archetype is unknown and no weights are given.
    std::optional<stats::StatSheet> sheet(const stats::StatDesignData& design, std::string_view archetype,
                                          uint32_t level, int elite_rank = 0,
                                          const std::map<std::string, int>* weights = nullptr,
                                          const std::string& scaling = "NPC_Elite_Scalar") const {
        return sheet_for(design, archetype, level, elite_rank, weights, scaling);
    }

private:
    static constexpr uint64_t kMaxHealthStat = 0x631f5d125679ULL;
    static constexpr uint64_t kHealthStat = 0x631f5cd65678ULL;
    // `ExperienceDecay` in design/stat-equations.json.
    static constexpr uint64_t kExperienceDecayEquation = 0x5429e86fda7c0000ULL;
    // `NPC_Base_Reward_Multiplier` in design/stat-formulas.json.
    static constexpr uint64_t kRewardMultiplierFormula = 6064632139336385412ULL;

    // The sheet a mob's numbers come from: the same chain and the same weights
    // whether health or a reward multiplier is being asked for.
    std::optional<stats::StatSheet> sheet_for(const stats::StatDesignData& design,
                                              std::string_view archetype, uint32_t level,
                                              int elite_rank,
                                              const std::map<std::string, int>* weights = nullptr,
                                              const std::string& scaling = "NPC_Elite_Scalar",
                                              const std::vector<std::string>* tags = nullptr) const;
    std::vector<NpcStatDistribution> records_;
};
}
