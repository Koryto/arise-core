#include "features/combat/data/player_hit_defense.h"

#include "abilities/ability_hit_catalog.h"
#include "abilities/ability_catalog.h"
#include "abilities/guard_block.h"
#include "protocol/emit/hit_confirmation_codec.h"

namespace aoc::combat {

std::optional<bool> player_hit_roll_eligible(const std::optional<abilities::HitRollRules>& rules,
    bool tagged_health, uint64_t source_type) {
    if (!rules) return std::nullopt;
    // 1461E3130 caches eligibility from hit EventTags and Health only.
    // The item affects rate expressions separately; docs/tank-fixes.md.
    if (rules->force_roll) return true;
    // Native miss/block gates admit Ability, Projectile, Hit and Lingering
    // sources. Effect and Reaction ticks do not inherit a direct-hit roll.
    // See docs/tank-fixes.md.
    const bool source_allowed = source_type == abilities::kAbilityRecordType
        || source_type == abilities::AbilityHitCatalog::kProjectileType
        || source_type == abilities::AbilityHitCatalog::kHitType
        || source_type == abilities::AbilityHitCatalog::kLingeringType;
    return !rules->force_cant && tagged_health && source_allowed;
}

uint8_t player_hit_block_flags(uint8_t flags, bool guarding, bool passive_block) {
    namespace emit = protocol::emit;
    if (flags & emit::kHitMiss) return flags;
    if (guarding) return flags | emit::kHitBlock | emit::kHitActiveBlock;
    if (flags & emit::kHitBlock) return flags;
    return flags | (passive_block ? emit::kHitBlock : 0);
}

uint8_t player_hit_lethal_flags(uint8_t flags, bool lethal) {
    return static_cast<uint8_t>((flags & ~protocol::emit::kHitLethal)
        | (lethal ? protocol::emit::kHitLethal : 0));
}

std::vector<protocol::emit::HitInstance> player_guard_confirmations(protocol::emit::HitInstance hit,
    const abilities::GuardBlockRecords& records, uint64_t reaction_instance) {
    abilities::block_with_guard(hit, records);
    std::vector<protocol::emit::HitInstance> hits{hit};
    if (const auto reaction = abilities::guard_block_reaction(hit, records, reaction_instance))
        hits.push_back(*reaction);
    return hits;
}

}  // namespace aoc::combat
