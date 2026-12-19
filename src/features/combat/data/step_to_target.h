#pragma once

#include <string_view>

namespace aoc::combat {

/// Whether the ability moves its caster to the actor its confirmation names: the client's teleport notify reads
/// `UAbilityInst.Targets` (protocol-ref) and `BP_ShadowStepTeleportScript` steps behind the owner of that
/// primitive (teleport record `Rogue_Shadowstep_TeleportBehind`, target "Target", docs/re/teleport-records.json);
/// an empty target list returns false there (docs/re/teleport-scripts.txt:320-337), so such a use moves nobody.
/// The server therefore names that actor before the use is paid for, or refuses it (#1623).
constexpr bool steps_to_cast_target(std::string_view ability) { return ability == "Rogue_Shadowstep"; }

}  // namespace aoc::combat
