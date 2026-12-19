#include "world/npc_slay.h"

#include "world/npc_combat.h"

namespace aoc::world {

SlayChoice choose_slay_target(const NpcCombatWorld& world, std::optional<uint64_t> selected, bool selected_is_wagon) {
    SlayChoice choice;
    if (!selected) {
        choice.refusal = "Nothing is selected: click the creature to slay first, then !slay. Nothing changed.";
        return choice;
    }
    const auto* found = world.find(*selected);
    if (!found) {
        choice.refusal = "Your selection is not a creature the server fights (a player, an object or something "
                         "out of reach). Nothing changed.";
        return choice;
    }
    if (selected_is_wagon) {
        choice.refusal = found->id + " is a caravan wagon: its fall is the caravan's, not a creature's. "
                                     "Nothing changed.";
        return choice;
    }
    if (!found->alive()) {
        choice.refusal = found->health > 0 ? found->id + " is held out of the world by a population gate. "
                                                         "Nothing changed."
                                           : found->id + " is already dead. Nothing changed.";
        return choice;
    }
    if (!found->attackable()) {
        choice.refusal = found->id + " cannot be hurt (it is untouchable). Nothing changed.";
        return choice;
    }
    choice.creature = found;
    return choice;
}

}  // namespace aoc::world
