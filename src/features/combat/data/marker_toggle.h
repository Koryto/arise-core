#pragma once
// Essence Infusion's second press fires a separate Cancel hit. It has no
// generic Toggle tag or EffectsIds entry: its own apply/cancel hit records
// carry the standing marker (design/effect-records.json:54311).
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace aoc::abilities { struct EffectHit; }

namespace aoc::combat {

std::optional<uint64_t> marker_toggle_cancel(const aoc::abilities::EffectHit& applies,
    const std::vector<const aoc::abilities::EffectHit*>& siblings,
    const std::function<bool(uint64_t)>& held);

}  // namespace aoc::combat
