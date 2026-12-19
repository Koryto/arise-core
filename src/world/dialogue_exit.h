#pragma once
// What a dialogue's end runs: the OnExit actions of the nodes it showed.
//
// DEVIATION, approved on 2026-10-17 (#46 round 4). The rule is ours, not read from retail. The user was asked:
// "Rule: when a dialogue ends, run the OnExit actions of each node visited, in order. The Warhelm Curse can then be
// finished and Ode to Lenya still plays." and answered "2 OK".
//
// Nothing held says when retail runs a node's OnExit. The CacheDB gives 13 nodes of design/dialogues.json an
// OnExitDialogueActions list (FDialogueNode +0xB8, client type layout);
// none of the five client functions that look an FDialogueNode up reads it, and the dumps and the SDK name no
// moment (docs/npc-interaction-vendor-quest.md, "When a node's OnExit actions run is not in the sources"); the
// FDialogueInstance the client holds names PreviousNode and CurrentNode and no list of the nodes visited
// (client type layout); and no capture reaches an OnExit node (915 files and the caravan
// captures, scanned for every dialogue node id: research4/onexit/report.md, Q3). So there is no timing to copy.
//
// The rule chosen: when a dialogue ends -- a choice that closes it, Esc or "continue" on a node with no choice,
// walking away, or the dialogue opening again over itself (`GameServer::close_dialogue`, dialogue.inl) -- the OnExit
// actions of every node it showed run, once per node, in the order the nodes were first shown, after the dialogue's
// reset. A node is visited when `story_node_shown` shows it (story_quests.inl). What that moves:
//
//   * The Warhelm Curse (By Order of the Purifier): the four villagers' curse talks (Furley, Kole, Ainsley and Leo's
//     Villager03_4, 01_4, 04_4 and 05_4), whose OnExit increments the objective the talk stands for, and Lenya's
//     Villager02_4, whose OnExit increments IsLionholdSafe; the poem's Examine_ReadOde and the three Examine_*
//     objectives of the book, the wall and the signs.
//   * Lenya's Villager02_4 is on the way to Ode to Lenya's offer. Running its OnExit when the dialogue ends, not
//     when the node is entered, is what lets the player read on to the offer and accept it: the quest is taken
//     before IsLionholdSafe is finished, so both quests go on. A character who ends the talk at Villager02_4
//     without taking Ode to Lenya finishes IsLionholdSafe, and Ode to Lenya, whose rule asks it Active, is not
//     offered to that character afterwards.
//   * Sword Edge to Flame's Wiyakoni_18 and the Conclave's UncursedJournal_2 complete objectives that an OnEnter or
//     a choice completes too: the second completion does nothing.
//
// Nothing here knows the server: the caller (GameServer::close_dialogue) runs what this returns through the same
// handler a node's OnEnter goes through (run_story_dialogue_actions), and `test_dialogue_exit` runs it with no server
// at all.
#include "world/dialogue_catalog.h"

#include <cstdint>
#include <vector>

namespace aoc::world {

/// The quest actions (DialogueAction::quest_action) of the OnExit lists of the nodes in `visited`, in the order
/// the nodes were first visited. A node visited more than once counts once; a node `catalog` does not hold is
/// skipped, as is any action that is no quest's (an OnExit that opens a window or fires a response is no part of
/// this rule). The pointers point into `catalog` and live as long as it does.
std::vector<const DialogueAction*> exit_actions(const DialogueCatalog& catalog, const std::vector<uint64_t>& visited);

}  // namespace aoc::world
