// ============================================================================
//  protocol/actors/npc_templates.h
//
//  Registry of the NPC blueprint classes we can spawn natively.  Each entry is
//  a generated header under npc_templates/ (see npc_spawn_template.h for what
//  a template is and tools/generate_npc_template.py for how one is made).
//
//  Adding an NPC class: decode one of its captured ActorOpens with the
//  generator, include the header here, add it to the table.
// ============================================================================
#pragma once

#include "protocol/actors/npc_spawn_template.h"
#include "protocol/actors/npc_templates/goblin_languid_goblin.h"
#include "protocol/actors/npc_templates/node_villager_m.h"
#include "protocol/actors/npc_templates/node_villager_f.h"

#include <string_view>

namespace aoc::protocol::actors {

inline constexpr const NpcSpawnTemplate* kNpcTemplates[] = {
    &npc_templates::kNodeVillagerM,
    &npc_templates::kGoblinLanguidGoblin,
    &npc_templates::kNodeVillagerF,
};

/// Look a template up by its class name ("Node_Villager_M"); nullptr if unknown.
inline const NpcSpawnTemplate* find_npc_template(std::string_view name) {
    for (const NpcSpawnTemplate* t : kNpcTemplates) {
        if (name == t->name) return t;
    }
    return nullptr;
}

} // namespace aoc::protocol::actors
