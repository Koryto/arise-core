#pragma once
// A loot table's question about the looter's story quests:
//
//   Player_ObjectiveStateEquals(GetPlayer(), "<objective record name>", EObjectiveState::<state>)
//
// Two kinds of table ask it. A gathering node's: the Solvanna Root's sub-table of Plant_Daffodil, predicate
// `Player_ObjectiveStateEquals(GetPlayer(), "SQO_0114_EotGH_05d_TurnIn_Root", EObjectiveState::Active)&&
// Player_GetItemCount(...) < 5` (design/gathering-records.json, reward_tables/0x5429e75b148b0000/predicate). A
// creature's: one container of design/creature-loot.json (tables/0x5429e501c8c9004d/containers/0/grant_predicate,
// the objective "CSQ_NOB_0017_BOB_TLS_CollectTheStoneTablet"). Both read the same three arguments, so the call is read
// here once: the player (GetPlayer(), a number), the objective's record name (a string) and the state (an enum name,
// which the expression parser hands over as text, stats::Argument::text).
//
// The function is a client script function: "Player_ObjectiveStateEquals" and its snake_case twin
// "get_player_objective_state_equals" are named by client_routine (protocol notes PLAYER KEYWORDS wire-spec.txt:1974-1975).
// No dump holds its body, so what "equals" compares rests on the name and on EObjectiveState, the enum of the
// state: Active 0, Hidden 1, Complete 2, Failed 3, Visible 4
// (client type layout; the names are in the client's strings,
// protocol notes). Who answers, and for which states, is the looter's: the world side
// (world/loot_quest_state.h) answers from the character's story quests.
#include "stats/stat_expression.h"

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::items {

/// Whether the looter's objective `objective` (the record name the table writes) is in `state` (the text the table
/// writes, "EObjectiveState::Active"). Nothing: the looter cannot say for that state.
using ObjectiveStateAsk = std::function<std::optional<bool>(std::string_view objective, std::string_view state)>;

/// The value of one `Player_ObjectiveStateEquals(...)` call whose arguments are `arguments`: 1 when the looter says
/// the objective is in the state, 0 when it says not, and 0 when there is no looter to ask (`ask` unset: no objective
/// is in any state). Throws stats::ExpressionError when the call is not of the shape above, or when the looter cannot
/// say for that state, so the roll's own error channel names the table and nothing is guessed.
float player_objective_state_equals(const ObjectiveStateAsk& ask, const std::vector<stats::Argument>& arguments);

}  // namespace aoc::items
