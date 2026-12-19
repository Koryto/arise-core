// Holds the body of corruption_effect.h; the header's own file comment explains the thing.
#include "features/pvp/net/corruption_effect.h"

#include "features/pvp/data/corruption_rules.h"

#include <spdlog/spdlog.h>

namespace aoc::pvp {

std::optional<uint64_t> CorruptionEffect::wanted(const stats::StatDesignData* design, const std::string& char_id) const {
    // Holding no Corruption is tier 0 (the curve's first key is 0 at 0, design/stat-curves.json:2758): no icon, and
    // neither the tier curve nor the design is asked. A GM's `!pvp corrupted` is the Corrupted tier with none held.
    const float held = flags_.held(char_id).corruption;
    if (!(held > 0.0f) || !design) return std::nullopt;
    const auto tier = corruption_rules::corruption_tier(*design, held);
    return tier ? corruption_effect_for_tier(*tier) : std::nullopt;
}

void CorruptionEffect::reconcile(const std::string& client_key, const std::string& char_id,
                                 const stats::StatDesignData* design) {
    const auto want = wanted(design, char_id);
    const auto shown = sink_.shown_corruption_effect(client_key);
    if (shown == want) return;
    if (shown) {
        sink_.take_off(client_key, *shown);
        spdlog::debug("[PvP] {}'s Corruption effect {:#x} taken off", char_id, *shown);
    }
    if (want) {
        sink_.show_endless(client_key, *want);
        spdlog::debug("[PvP] {} holds {} Corruption: effect {:#x} shown", char_id, flags_.held(char_id).corruption, *want);
    }
}

}  // namespace aoc::pvp
