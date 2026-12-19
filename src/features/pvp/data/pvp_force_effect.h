#pragma once

#include "features/pvp/data/pvp_rules.h"

#include <cstdint>

namespace aoc::pvp {

/// The effect a player's PvP force flag (ServerSetPvpFlag, the Alt+F toggle) puts on them: the buff whose icon stands
/// under the name while the flag is on. Loaded from design/pvp-rules.json (`pvp_force_flag_effect_id`, DefaultCombat.ini
/// PvpForceFlagEffectId -> General_PVPForceFlag). docs/pvp-flag.md, "The force flag's icon".
inline uint64_t pvp_force_flag_effect_id() { return pvp_rules().pvp_force_flag_effect_id; }

/// What the force flag's icon needs now (GameServer::show_pvp_force_effect, each replication pass): shown while the
/// flag is on, taken off once it is off, and nothing while the two agree. `enabled` is the off switch
/// (AOC_PVP_FORCE_FLAG_EFFECT_OFF): off, none is shown. The switch is read once per process and the shown entries are
/// the connection's, so with it off no icon ever stands; Hide for one that did is only a fallback.
enum class ForceFlagIcon { Keep, Show, Hide };

constexpr ForceFlagIcon force_flag_icon(bool flag, bool shown, bool enabled = true) {
    if (!enabled) return shown ? ForceFlagIcon::Hide : ForceFlagIcon::Keep;
    if (flag == shown) return ForceFlagIcon::Keep;
    return flag ? ForceFlagIcon::Show : ForceFlagIcon::Hide;
}

}  // namespace aoc::pvp
