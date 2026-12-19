#pragma once

#include "world/npc_effect_context.h"
#include "stats/stat_sheet.h"

namespace aoc::world { class NpcStatCatalog; }

namespace aoc::combat {

// Actual NPC distribution/scalar plus each live held modifier once. Used
// for native damage's full recipient view; the NPC effect view keeps its live deltas.
std::optional<stats::StatSheet> npc_effect_stats(const stats::StatDesignData& design,
    const world::NpcStatCatalog& catalog, const world::NpcCombatant& npc,
    std::chrono::steady_clock::time_point now);

enum class DamageContextMode { Magical, Tagged, ItemAware };

// Native damage shares DamageMod. The tagged mode resolves power/defence from
// each hit; item-aware mode additionally requires known current weapon tags.
class NativeDamageContext final : public world::EffectContext {
public:
    NativeDamageContext(world::EffectTargetView target, const stats::StatDesignData& design,
        std::chrono::steady_clock::time_point now, const world::EffectUse& use,
        const world::ReactionEvent& hit, const stats::INamedRecords* names = nullptr,
        const world::RelationshipCatalog* relationships = nullptr,
        const std::vector<std::pair<uint64_t, double>>* bindings = nullptr,
        DamageContextMode mode = DamageContextMode::Magical, float hit_damage_multiplier = 1,
        const world::ReactionEvent* causal_hit = nullptr, float hit_critical_damage = 0,
        float hit_penetration = 1);

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override;

private:
    float caster(std::string_view name) const;
    float recipient(std::string_view name) const;
    float native(std::string_view function) const;
    const stats::StatDesignData& design_;
    world::EffectTargetView target_;
    const world::EffectUse& use_;
    const world::ReactionEvent& hit_;
    const world::RelationshipCatalog* relationships_;
    const std::vector<std::pair<uint64_t, double>>* bindings_;
    DamageContextMode mode_;
    float hit_damage_multiplier_ = 1;
    float hit_critical_damage_ = 0;
    float hit_penetration_ = 1;
    std::string power_school_ = "Magical";
    std::string defence_school_ = "Magical";
    std::string aspect_;
};

}  // namespace aoc::combat
