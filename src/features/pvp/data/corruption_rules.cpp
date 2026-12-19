// Holds the bodies of corruption_rules.h; the header's own file comment explains the thing.
#include "features/pvp/data/corruption_rules.h"

#include "stats/stat_design_data.h"

#include <algorithm>
#include <cmath>

namespace aoc::pvp::corruption_rules {

namespace {

int64_t level_gap(uint32_t killer_level, uint32_t victim_level) {
    return static_cast<int64_t>(killer_level) - static_cast<int64_t>(victim_level);
}

/// The all-zero guid is what an alignment without an instance is written with (protocol/emit/alignment_codec.h, `Alignment`).
bool is_no_instance(const auto& instance) {
    return std::all_of(instance.begin(), instance.end(), [](uint32_t word) { return word == 0; });
}

/// An `attacker_record` held by `attackers` and a `defender_record` held by `defenders` under one non-zero guid.
bool meet(const std::vector<protocol::emit::Alignment>& attackers, uint64_t attacker_record,
          const std::vector<protocol::emit::Alignment>& defenders, uint64_t defender_record) {
    for (const auto& attacker : attackers) {
        if (attacker.record_id != attacker_record) continue;
        for (const auto& defender : defenders) {
            if (defender.record_id != defender_record) continue;
            for (const auto& instance : attacker.instances)
                if (!is_no_instance(instance)
                    && std::find(defender.instances.begin(), defender.instances.end(), instance) != defender.instances.end())
                    return true;
        }
    }
    return false;
}

}  // namespace

float added_on_kill(uint32_t killer_level, uint32_t victim_level, float killer_blight) {
    const auto& params = pvp_rules().corruption;
    const auto gap = level_gap(killer_level, victim_level);
    const double base =
        gap >= params.level_gap ? 1.0 + static_cast<double>(std::max<int64_t>(0, gap)) * params.corruption_per_level : 1.0;
    return static_cast<float>(base + static_cast<double>(killer_blight) * params.blight_weight);
}

float blight_on_kill(uint32_t killer_level, uint32_t victim_level) {
    const auto& params = pvp_rules().corruption;
    const auto gap = level_gap(killer_level, victim_level);
    return static_cast<float>(gap >= params.level_gap ? 1.0 + static_cast<double>(gap) * params.blight_per_level : 1.0);
}

float reduction_on_death(float corruption) {
    const auto& params = pvp_rules().corruption;
    const double held = corruption;
    double reduce = std::max(params.minimum_reduction, held * params.reduction_share);
    if (held - reduce < params.remainder) reduce = held;
    return static_cast<float>(std::max(0.0, reduce));
}

bool event_opponents(const std::vector<protocol::emit::Alignment>& killer_alignments,
                     const std::vector<protocol::emit::Alignment>& victim_alignments, uint64_t attacker_record,
                     uint64_t defender_record) {
    if (!attacker_record || !defender_record) return false;
    return meet(killer_alignments, attacker_record, victim_alignments, defender_record)
        || meet(victim_alignments, attacker_record, killer_alignments, defender_record);
}

std::optional<int> corruption_tier(const stats::StatDesignData& design, float corruption) {
    const auto* curve = design.curve_named(kTierCurve);
    if (!curve) return std::nullopt;
    // Corruption_Tier = Floor(EvalCurve(Corruption->CorruptionTier, Corruption)) (design/stat-definitions.json:19493).
    const float tier = std::floor(curve->evaluate(std::isfinite(corruption) ? corruption : 0.0f));
    return std::isfinite(tier) ? static_cast<int>(tier) : 0;
}

std::optional<float> damage_multiplier(const stats::StatDesignData& design, int attacker_tier,
                                       bool target_non_combatant) {
    // BurnFormula (design/stat-formulas.json:2768): `Damp` stays 0 unless the instigator's Corruption_Tier is above 0 and
    // the target has NonCombatant and neither Combatant nor Corrupted; the term ends `1.0 - Damp`, Damp being
    // EvalCurve(CorruptionTier->Dampening, tier).
    if (attacker_tier <= 0 || !target_non_combatant) return 1.0f;
    const auto* curve = design.curve_named(kDampeningCurve);
    if (!curve) return std::nullopt;
    return 1.0f - curve->evaluate(static_cast<float>(attacker_tier));
}

std::optional<ItemDropRange> item_drop_range(const stats::StatDesignData& design, int corruption_tier) {
    if (corruption_tier <= 0) return ItemDropRange{};
    const auto* min_curve = design.curve_named(kMinItemDropCurve);
    const auto* max_curve = design.curve_named(kMaxItemDropCurve);
    if (!min_curve || !max_curve) return std::nullopt;
    const auto count = [corruption_tier](const stats::StatCurve& curve) {
        const float value = std::round(curve.evaluate(static_cast<float>(corruption_tier)));
        return std::isfinite(value) && value > 0.0f ? static_cast<uint32_t>(value) : 0u;
    };
    ItemDropRange out;
    out.min = count(*min_curve);
    out.max = std::max(out.min, count(*max_curve));
    return out;
}

std::optional<CorruptionPenalties> corruption_penalties(const stats::StatDesignData& design, float corruption) {
    const auto tier = corruption_tier(design, corruption);
    if (!tier) return std::nullopt;
    if (*tier <= 0) return CorruptionPenalties{};
    const auto* damp = design.curve_named(kDampeningCurve);
    const auto* speed = design.curve_named(kMoveSpeedReduxCurve);
    const auto* drop = design.curve_named(kDropRateAdditiveCurve);
    if (!damp || !speed || !drop) return std::nullopt;
    const float t = static_cast<float>(*tier);
    const auto clamp_non_neg = [](float v) { return std::isfinite(v) && v > 0.0f ? v : 0.0f; };
    return CorruptionPenalties{
        std::clamp(clamp_non_neg(damp->evaluate(t)), 0.0f, 0.95f),
        clamp_non_neg(speed->evaluate(t)),
        clamp_non_neg(drop->evaluate(t)),
    };
}

float reduction_on_kill_npc(float base_reward_mult, float base_xp_mult, float level_delta_mult) {
    // GameStatProfile 0x636A8AD25678: avgKillsPerRedux from design/pvp-rules.json.
    if (!std::isfinite(base_reward_mult) || !std::isfinite(base_xp_mult) || !std::isfinite(level_delta_mult)) return 0.0f;
    const double avg_kills_per_redux = pvp_rules().corruption.avg_kills_per_redux;
    if (!(avg_kills_per_redux > 0.0)) return 0.0f;
    const double raw = static_cast<double>(base_reward_mult) * static_cast<double>(base_xp_mult)
                     * static_cast<double>(level_delta_mult) / avg_kills_per_redux;
    if (!std::isfinite(raw) || raw <= 0.0) return 0.0f;
    return static_cast<float>(std::clamp(raw, 0.0, 1.0));
}

}  // namespace aoc::pvp::corruption_rules
