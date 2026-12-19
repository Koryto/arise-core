#pragma once
// The death of an NPC (docs/abilities.md).
//
// An empty health bar is not a death: the client keeps the mob standing until
// `NPCCombatInfo::bIsDead` arrives, whose `OnRep_IsDead` plays the death and
// starts the corpse's `DeathLifespan`.
//
// The handle is read out of the running client rather than derived
// (`design generator NPCCombatInfo`), which is the lesson of every
// closed connection this protocol has cost:
//
//   1 bReplicates, 2 bIsActive, 3 bIsTargeting, 4 bInfiniteStamina,
//   5 bIsDead, 6 CurrentStatusEffects, 7 ActiveTargets, ...
//
// The property stream is the one a player's death uses too, because the bit
// lives on the base class both components share (combat_info_codec.h); only
// the address differs.
//
// The component is a stably named subobject of the NPC, minted with it, so it
// needs its whole network GUID: it is not addressable through a player block.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/combat_info_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>

namespace aoc::protocol::emit {

class NpcCombatCodec {
public:
    static constexpr uint32_t kIsDead = CombatInfoCodec::kIsDead;

    /// `not_targetable`: bNotTargetable too, set for a creature no player may select (an ambient critter),
    /// cleared for one whose class default says not targetable but which retail lets a player select (a huntable).
    static BunchWriter is_dead(uint64_t object_id, uint32_t server_id, uint32_t randomizer, bool dead,
                               std::optional<bool> not_targetable = std::nullopt) {
        const auto body = CombatInfoCodec::is_dead_properties(dead, not_targetable);
        return write_subobject_rep_layout_block({object_id, server_id, randomizer}, body);
    }

    /// `bInCombat` on a creature's NPCCombatInfo (`guards.combat_info`;
    /// docs/creature-ai.md, "Guards"): a fighter's while it fights a creature.
    static BunchWriter in_combat(uint64_t object_id, uint32_t server_id, uint32_t randomizer, bool in_combat) {
        const auto body = CombatInfoCodec::in_combat_properties(in_combat);
        return write_subobject_rep_layout_block({object_id, server_id, randomizer}, body);
    }
};
}
