#include "world/dialogue_exit.h"

#include <set>

namespace aoc::world {

std::vector<const DialogueAction*> exit_actions(const DialogueCatalog& catalog, const std::vector<uint64_t>& visited) {
    std::vector<const DialogueAction*> out;
    std::set<uint64_t> counted;
    for (const uint64_t id : visited) {
        if (!counted.insert(id).second) continue;
        const DialogueNode* node = catalog.node(id);
        if (!node) continue;
        for (const auto& action : node->on_exit)
            if (action.quest_action()) out.push_back(&action);
    }
    return out;
}

}  // namespace aoc::world
