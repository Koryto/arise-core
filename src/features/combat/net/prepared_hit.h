#pragma once
// Values prepared by native CreateHit before any recipient is applied.
// FEffectApplicationInst/FDispelInst: client type layout,
// 15198; native protocol-ref. See docs/tank-fixes.md.
#include "world/status_effects.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

enum class PreparedEffectPhase { Prepare, Apply };

struct PreparedEffectApplication {
    uint64_t effect_id = 0;
    std::string name;
    int stacks = 0;
    bool duration_override = false;
    float duration = 0;
    // SDK EApplyEffectFlag: None0, Resisted1, Immune2. These are evaluated
    // explicitly during preparation, never inferred from a missing reader.
    uint8_t flags = 0;
};

struct PreparedEffectRemoval {
    world::StatusEffect held;
    int stacks = 0;
};

struct PreparedHitPayload {
    uint64_t actor = 0;
    uint64_t hit_record = 0;
    std::vector<std::pair<uint64_t, double>> hit_terms;
    std::vector<PreparedEffectRemoval> removals;
    std::vector<PreparedEffectApplication> applications;
};

} // namespace aoc::net
