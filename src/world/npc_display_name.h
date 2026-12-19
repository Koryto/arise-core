#pragma once
// The name an NPC's nameplate shows: BaseCharacterInfo h8 in the open that
// net/npc/npc_emitter.cpp builds. The rule lives here, apart from the emitter,
// so it can be asked and tested without building an open.
#include <string>
#include <string_view>

namespace aoc::world {

struct NpcPlacement;   // world/npc.h

/// The name an NPC's open sends as BaseCharacterInfo h8. An instance the
/// population renamed is shown by that name: the three Ancient Lords share
/// the Blueprint "Ancient Bane" and are Inibre, Reviex and Jijurix. Only a
/// placement that says nothing falls back to the class default, its
/// Blueprint's own name (`monster_definition->display_name`), and one with
/// neither has no name to show: the empty string. A class a house rule renames
/// (`display_name_override`, config/design-corrections.json) is shown by that
/// name wherever its row says nothing or only repeats the class's own name. The
/// answer is a reference into the placement or the definition it holds, valid
/// as long as they are.
const std::string& npc_display_name(const NpcPlacement& placement);

/// Whether a population's or a catalog's text names a creature: anything but
/// the empty string and the design data's "0", which world.json gives 40
/// Node_Villager_F and _M rows. A class that hides its nameplate is named all
/// the same, as retail names it: the replay opens the Anxious Settler, a
/// Node_Villager_F, with her name (docs/monster-population.md, "Names").
bool is_name(std::string_view text);

/// Whether an NPC's open shows the nameplate its class hides: BaseCharacterInfo
/// h15, `bHideNameplate`, sent false. Only for a character with an NPC body
/// (`placement_has_appearance`) that its own row names (`is_name`): Kyra
/// Bruunslayer and the travellers of Quest_NPC_Master_Nameless, the Anxious
/// Settlers of Node_Villager_F and _M. Not for a nameless row, whose name
/// would be its class's ("Quest NPC Master"), and not for an animal whose row
/// names it (Ram_Docile's "Hammerhoof Ram", Raven_Perched1_Passive's "Raven"),
/// which carries its own mesh. Retail hides these plates and sends no h15 in
/// such an open (docs/monster-population.md, "Names"); the user asked for the
/// name over the head after the starting-area round of 2026-10-13.
bool shows_hidden_nameplate(const NpcPlacement& placement);

/// The class an NPC's open names: its definition's, but Quest_NPC_Master for a
/// Quest_NPC_Master_Nameless whose plate is shown (`shows_hidden_nameplate`).
/// The Nameless class is Quest_NPC_Master with its Nameplate component's
/// template switched off (bVisible false and bHiddenInGame true,
/// config/monsters/blueprints/Quest_NPC_Master_Nameless.json:245-261), and h15
/// and h16 cannot switch it on: the client's nameplate update sets only
/// bHiddenInGame, and nothing in the client sets the plate's bVisible
/// (docs/open-defects.md, "A known name is not drawn over a hidden
/// nameplate"). Kyra Bruunslayer kept no plate over her head through two
/// rounds with both flags false. Its parent overrides none of that: opened as
/// Quest_NPC_Master, the class of retail's named, interactable NPCs, she has
/// the plate, and with it the floating text and the targeting decal the
/// Nameless class also switches off. Retail opens her as the Nameless class;
/// this goes with the name over the head the user asked for. The placement
/// must hold its definition.
std::string_view open_class_path(const NpcPlacement& placement);

}  // namespace aoc::world
