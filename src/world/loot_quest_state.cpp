#include "world/loot_quest_state.h"

#include <array>

namespace aoc::world {

namespace {

// An objective name a loot table asks, and the name this server runs that objective under. Approved on 2026-10-17
// (#46 round 4), one entry each; see the DEVIATION in the header.
struct ObjectiveTwin {
    std::string_view asked, served;
};
constexpr std::array<ObjectiveTwin, 1> kObjectiveTwins{{
    // The Final Call's 05d, "Give T'kano Solvanna Root" (0x5429e8cf356e15f1): the predicate of CSQ_0114_EotGH_SolvannaRoot
    // (design/gathering-records.json reward_tables/0x5429e75b148b0000) names it without the prefix every objective of
    // the quest data carries here, and the quest data has no objective of the old name.
    {"SQO_0114_EotGH_05d_TurnIn_Root", "zLegacy_SQO_0114_EotGH_05d_TurnIn_Root"},
}};

}  // namespace

std::string_view LootQuestState::served_name(std::string_view asked) {
    for (const auto& twin : kObjectiveTwins)
        if (twin.asked == asked) return twin.served;
    return asked;
}

std::optional<bool> LootQuestState::objective_state_equals(std::string_view objective, std::string_view state) const {
    if (state != "EObjectiveState::Active") return std::nullopt;
    const auto name = served_name(objective);
    for (const auto& running : book_.active()) {
        const auto* quest = catalog_.quest(running.quest);
        if (!quest) continue;
        for (const auto& candidate : quest->objectives)
            if (candidate.name == name)
                return book_.objective_state(running.quest, candidate.id, "Active").value_or(0) != 0;
    }
    return false;
}

}  // namespace aoc::world
