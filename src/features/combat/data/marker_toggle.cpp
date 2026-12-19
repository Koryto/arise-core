#include "features/combat/data/marker_toggle.h"

#include "abilities/notify_hits.h"

#include <algorithm>

namespace aoc::combat {

std::optional<uint64_t> marker_toggle_cancel(const aoc::abilities::EffectHit& applies,
        const std::vector<const aoc::abilities::EffectHit*>& siblings,
        const std::function<bool(uint64_t)>& held) {
    if (applies.effects.empty()) return std::nullopt;
    for (const auto& effect : applies.effects)
        if (!effect.effect_id || !held(effect.effect_id)) return std::nullopt;
    for (const auto* cancel : siblings) {
        // Expire is another removes-only sibling, but it has its own
        // unlearned-skill requirement. A press must use the unconditional
        // Cancel hit and remove precisely the marker the apply hit put on.
        if (!cancel || cancel->id == applies.id || !cancel->requirement.empty()
            || !aoc::abilities::only_removes(*cancel)) continue;
        const bool matches = std::all_of(applies.effects.begin(), applies.effects.end(), [&](const auto& effect) {
            return std::find(cancel->removes.begin(), cancel->removes.end(), effect.effect) != cancel->removes.end();
        });
        if (matches) return cancel->id;
    }
    return std::nullopt;
}

}  // namespace aoc::combat
