#pragma once
// One attributed effect entry for its target's owner and every observer.
// NPC sources must name the CharacterGuid used when that creature spawned
// (docs/wounded-stacking.md, "Source display").
#include "protocol/emit/effect_instance_codec.h"
#include "world/status_effects.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace aoc::combat {

struct EffectSourceLookup {
    using Guid = std::array<uint32_t, 4>;
    std::function<std::optional<Guid>(const std::string&)> player;
    std::function<std::optional<Guid>(uint64_t)> npc;
};

aoc::protocol::emit::EffectInstance effect_instance(
    const aoc::world::StatusEffect& effect, double start_time, float duration, float tick_time,
    const EffectSourceLookup& sources);

}  // namespace aoc::combat
