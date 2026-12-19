#include "items/loot_objective_state.h"

#include <string>

namespace aoc::items {

float player_objective_state_equals(const ObjectiveStateAsk& ask, const std::vector<stats::Argument>& arguments) {
    // (GetPlayer(), "<objective>", EObjectiveState::<state>): the player is a number, the other two are text.
    if (arguments.size() != 3 || arguments[0].record || arguments[0].text || !arguments[1].text || !arguments[2].text)
        throw stats::ExpressionError("Player_ObjectiveStateEquals wants a player, an objective name and an EObjectiveState");
    if (!ask) return 0;
    const auto answer = ask(*arguments[1].text, *arguments[2].text);
    if (!answer)
        throw stats::ExpressionError("a loot table cannot ask whether an objective is " + *arguments[2].text);
    return *answer ? 1.0f : 0.0f;
}

}  // namespace aoc::items
