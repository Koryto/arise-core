#pragma once

// Cleric target selection the server decides, not the client.
//
// Cleric_Judgment's montage is two steps: Judgment_Enemy (damage) and
// Judgment_Friend (heal) (design/ability-gates.json, design/ability-damage.json).
// The client sends an animation index. A hostile target takes the enemy
// step; anything else (a friend, or nobody) takes the ally step, which
// heals the selected friend or the caster. An ability that does not split
// that way is left alone: Smite's two steps both damage, and Consecrating
// Wave puts the harm and the heal in one step.
//
// Consecrating Wave's ally hit is Self+Ally inside a cone
// (Cleric_ConsecratingWave_Ally). That is a volume share, not a lock-on.
// Healing Touch and Flash Cure are the same Self+Ally mask with no volume,
// so they stay one target.
//
// A mask is a hit record's ApplicableTargets, read with world/relationships.h's
// `affected_target` bits (EAffectedTarget: Self 1, Enemy 2, Ally 4).

#include "world/relationships.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::abilities {

struct DispositionHit {
    bool damages_enemy = false;
    bool heals_ally = false;
};

// The step that matches the target. nullopt when the ability does not
// split an enemy-damage step from an ally-heal step, or when the client's
// index already matches.
inline std::optional<int> step_for_disposition(const std::vector<std::vector<DispositionHit>>& steps,
                                               int client_index, bool hostile) {
    int enemy = -1;
    int ally = -1;
    for (int i = 0; i < static_cast<int>(steps.size()); ++i) {
        bool damages = false;
        bool heals = false;
        for (const auto& hit : steps[i]) {
            damages = damages || hit.damages_enemy;
            heals = heals || hit.heals_ally;
        }
        if (damages && !heals) {
            if (enemy >= 0) return std::nullopt;
            enemy = i;
        }
        if (heals && !damages) {
            if (ally >= 0) return std::nullopt;
            ally = i;
        }
    }
    if (enemy < 0 || ally < 0) return std::nullopt;
    const int want = hostile ? enemy : ally;
    if (want == client_index) return std::nullopt;
    return want;
}

// A Self+Ally heal whose targeting is a volume. A hit that also names
// enemies is the harm half and is not shared.
inline bool shares_volume_heal(uint8_t targets, bool has_volume) {
    namespace target = aoc::world::affected_target;
    return has_volume && (targets & target::kAlly) != 0 && (targets & target::kEnemy) == 0;
}

// A Self+Ally or Party/Raid-only friendly lock-on with no volume: Bless Weapon, Barrier,
// Bard Gambit. A volume (Consecrating Wave) is not this — that share is the cone.
inline bool friendly_lockon_buff(uint8_t targets, bool has_effects, bool has_volume) {
    namespace target = aoc::world::affected_target;
    const bool self_and_ally = (targets & target::kSelf) != 0 && (targets & target::kAlly) != 0;
    const bool party_or_raid = (targets & (target::kParty | target::kRaid)) != 0;
    return has_effects && !has_volume && (targets & target::kEnemy) == 0
        && (self_and_ally || party_or_raid);
}

}  // namespace aoc::abilities
