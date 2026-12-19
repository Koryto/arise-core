#pragma once
// ============================================================================
//  net/npc/npc_roster_rules.h
//
//  Whether the bundled world population stands the spawn's own NPCs in place of
//  the NPC roster (config/npcs.json) at login. The bootstrap's NativeNpcs row
//  asks it through IGameServerHost::population_replaces_npc_roster
//  (net/emitters/world_bootstrap_emitter.cpp); the rule is here, apart from
//  GameServer, so a test can drive it.
//
//  And which roster entry the GM's default archetype (bare !spawn, !bot bodies)
//  comes from, which GameServer asks once it has read the roster.
// ============================================================================

#include "world/npc.h"

#include <string>
#include <vector>

namespace aoc::net {

/// What decides whether the bundled population replaces the NPC roster (config/npcs.json) at login.
struct NpcRosterContext {
    bool population_up = false;     // a monster population is loaded (the bundled one, unless population_named)
    bool population_named = false;  // an operator named a monster population file
    bool roster_named = false;      // an operator named a roster (--npc-config)
};

/// True only for a population that is up and that no operator replaced, with no operator-named
/// roster: then world.json stands the spawn's villagers and the roster would stand them twice.
///
/// The census behind it, config/npcs.json against config/monsters/populations/world.json: of the
/// roster's ten entries that were not goblins, seven are villagers standing 0-25 cm from a
/// villager slot of the group 6064631046359875588 (RVR_COMM_Aela_Gateway), so a login that stood
/// both showed each of them twice. The other three had no source in world.json: two villagers
/// placed by hand 3 m from the spawn, and the merchant placeholder (removed 2026-10-13). The
/// roster's seven goblins are the old test goblins, which the population's own goblins replace.
///
/// An operator who named a roster or a population chose what stands, so for them the roster
/// stands as written; with no population up, nothing else stands the spawn's villagers.
bool population_replaces_roster(const NpcRosterContext& context);

/// The GM default archetype (bare !spawn, !bot bodies): the first ambient entry's, in the roster
/// file's own order; "" when there is none.
///
/// The file's order, not the id order of the map GameServer keeps the roster in: the id order
/// made the merchant placeholder the default by an accident of its name (it sorted first), and
/// with that entry gone it would have made "goblin-1" the default. docs/chat-commands.md names
/// the rule as the file's order.
std::string roster_default_archetype(const std::vector<world::NpcPlacement>& placements);

}  // namespace aoc::net
