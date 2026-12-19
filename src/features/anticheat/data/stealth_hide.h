#pragma once
// Layer 2 of docs/anticheat.md: a stealthed player's position reaches only the observers who could perceive him. The pure rule; the
// remote-players component (features/players/net/remote_players.cpp) asks it per pair and closes the view of a hidden pair and
// opens none (not frozen: the client judges perception against the last position it was sent).
//
// What the client does by itself, and why the server may hold the position back (RE 2026-11-17, docs/anticheat.md "Layer 2"):
//   - UCombatHelper::StealthPerceptionCheck(stealther, observer), protocol notes a character not in stealth is
//     Observed; otherwise StealthDetection / StealthReveal (design/stat-equations.json:1307, :1312) with NO relation check.
//   - The client's updater re-evaluates every 1.0 s (timer +0xCEC, protocol notes) and reads the observer's
//     facing again each time: turning round flips Hidden to Detected within a second without any message. So the server cannot
//     rely on facing and ignores it here, and the margin below covers a second and a half of movement.
//   - It sets Revealed without the check for the local pawn itself and for a member of the local controller's group, party or raid
//     (AAoCPlayerController::IsPlayerInGroupByGUID protocol-ref). No guild or alliance exemption.
//   - The formulas read the stealther's REPLICATED location on the client.
// Everything else about the stealther (bInStealth, StealthLevel, effects, ability items, equipment) keeps going: the client needs it to
// run the formulas.
#include <algorithm>
#include <cstdint>
#include <vector>

#include "world/stealth_perception.h"

namespace aoc::anticheat {

/// design/stat-definitions.json:32678 (StealthPerceptionLevel). CombatStats' own expression is `GetCharacterLevel(GetInstigator())`
/// (design/stat-initializers.json:1351), so a sheet without the row perceives at the character's level, as `world::stealth_level` does
/// for the stealther.
inline constexpr uint64_t kStealthPerceptionLevelStat = 0x5429e7c056bd018fULL;

/// The observer's StealthPerceptionLevel off a sheet (`std::vector<world::StatValue>`; a template so this header need not include
/// world/character.h): the row when there is one, `level` otherwise.
template <class Sheet>
double observer_perception_level(const Sheet& sheet, double level) {
    const auto row = std::find_if(sheet.begin(), sheet.end(),
                                  [](const auto& stat) { return stat.stat_id == kStealthPerceptionLevelStat; });
    return row != sheet.end() ? static_cast<double>(row->value) : level;
}

/// What the rule needs of one pair. `distance_cm` is the three-axis distance, as the formula's own GetDistanceBetween.
struct StealthPair {
    bool stealthed = false;           // world::is_stealthed_to_observers: stealth on and not broken by Arcane Eye
    bool in_camo = false;             // Ranger_Camouflage (StealthDetection's InCamo term)
    double stealther_level = 0;       // the stealther's StealthLevel
    double observer_perception = 0;   // the observer's StealthPerceptionLevel
    double distance_cm = 0;
};

/// Whether the observer, turning round within the client's 1 s cadence and the stealther moving, could ever pass StealthDetection:
///   dist < Max(0, 1500 + diff*100) + margin  or  dist < diff*100 + margin,   diff = perception - StealthLevel
/// i.e. the client's own formula (world::stealth_detection, with the observer facing the stealther) with the stealther `margin_cm`
/// closer. A stealther not in stealth, or in camouflage, is always perceivable (the client's Observed state and InCamo term).
inline bool perceivable_by_range(const StealthPair& pair, double margin_cm) {
    if (!pair.stealthed || pair.in_camo) return true;
    if (pair.distance_cm < margin_cm) return true;   // the first term is never below 0
    world::StealthGeometry at;
    at.stealther_x = pair.distance_cm - margin_cm;   // observer at the origin, facing +x (yaw 0), the stealther on that axis
    return world::stealth_detection(at, pair.observer_perception - pair.stealther_level, false);
}

/// The rule: the stealther's position is withheld from this observer. `same_group`: the observer is the stealther's party or raid
/// member (the client exempts them, so they see him whatever the formula says). The observer being the stealther himself is the
/// caller's exemption: nobody is a viewer of his own body.
inline bool hidden_from(const StealthPair& pair, double margin_cm, bool same_group) {
    return !same_group && !perceivable_by_range(pair, margin_cm);
}

}  // namespace aoc::anticheat
