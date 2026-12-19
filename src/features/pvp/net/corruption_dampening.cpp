// Holds the body of corruption_dampening.h; the header's own file comment explains the thing.
#include "features/pvp/net/corruption_dampening.h"

#include "features/pvp/data/corruption_rules.h"

#include <spdlog/spdlog.h>

namespace aoc::pvp {

float corruption_dampening(const stats::StatDesignData* design, const PvpFlags& flags,
                           const std::string& attacker_char_id, const std::string& victim_char_id) {
    if (attacker_char_id.empty() || attacker_char_id == victim_char_id) return 1.0f;
    // Holding no Corruption is tier 0 (the curve's first key is 0 at 0, design/stat-curves.json:2758), and a victim who is
    // not green takes the blow whole: neither asks the design for a curve.
    const float held = flags.held(attacker_char_id).corruption;
    if (!(held > 0.0f)) return 1.0f;
    if (flags.state(victim_char_id).tier != PvpTier::NonCombatant) return 1.0f;
    // A server with no stat design loaded has already said so once, at load (GameServer::ensure_stat_design's
    // "[Stats] No stat design data" warning): the blow is whole, and not said again on every blow.
    if (!design) return 1.0f;
    const auto tier = corruption_rules::corruption_tier(*design, held);
    const auto multiplier = tier ? corruption_rules::damage_multiplier(*design, *tier, true) : std::nullopt;
    if (!multiplier) {
        // The loaded design data is missing a curve: undampened, and said every time so that it is seen. A server that
        // ships the export has both (design/stat-curves.json:2755, :2817).
        spdlog::error("[PvP] {}'s Corruption cannot dampen its blow on {}: the stat design lacks one of the curves {} and "
                      "{}; the blow is whole",
                      attacker_char_id, victim_char_id, corruption_rules::kTierCurve, corruption_rules::kDampeningCurve);
        return 1.0f;
    }
    if (*multiplier < 1.0f)
        spdlog::debug("[PvP] Corruption tier {} of {} dampens a blow on {} to x{:.2f}", *tier, attacker_char_id,
                      victim_char_id, *multiplier);
    return *multiplier;
}

}  // namespace aoc::pvp
