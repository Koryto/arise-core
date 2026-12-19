#pragma once
// What a loot table may ask of the looter's story quests: `Player_ObjectiveStateEquals(GetPlayer(), "<objective>",
// EObjectiveState::<state>)` (items/loot_objective_state.h), answered from the character's StoryQuestBook. A gathering
// roll (GatheringRollContext::objective_state_equals) and a creature's (CreatureLooter::objective_state_equals) are
// handed the same answer by GameServer.
//
// The objective is found by its record name among the quests the character has running: a table's name belongs to
// the objective of a quest the looter took, so an objective of a quest not taken, or a name no quest carries, is in no
// state.
//
// Only "EObjectiveState::Active" is answered. The server tracks an objective as awake, active, hidden, completed,
// succeeded and failed (StoryObjectiveState), and the only state any table in the design data asks is Active
// (design/gathering-records.json reward_tables/0x5429e75b148b0000/predicate; design/creature-loot.json tables/
// 0x5429e501c8c9004d/containers/0/grant_predicate). Active is the same reading the dialogue rules take of an
// objective: it is running and not yet done (StoryQuestBook::objective_state, query "Active"). Hidden, Complete,
// Failed and Visible are not asked by any table and no source says which flags of the server's they are, so they are
// not answered: the roll names the table in its notes instead of guessing.
//
// DEVIATION, approved on 2026-10-17 (#46 round 4), D10 of the Wiyakoni package (The Last Moot, Zinjala's Fury,
// The Final Call; the user's "3.OK looks good but dont know the context"). The Solvanna Root drops only from the
// sub-table CSQ_0114_EotGH_SolvannaRoot of Plant_Daffodil, whose predicate asks the objective
// `SQO_0114_EotGH_05d_TurnIn_Root`. The CacheDB carries that objective (0x5429e8cf356e15f1, "Give T'kano Solvanna Root",
// the 05d of The Final Call) as `zLegacy_SQO_0114_EotGH_05d_TurnIn_Root`, the name this server runs it under
// (design/story-quests.json), and no objective of the quest data has the old name. So the old name is read as its
// zLegacy twin (`served_name`). It is the only name read so: any other name is looked up as written.
#include "world/story_quest_catalog.h"
#include "world/story_quest_state.h"

#include <optional>
#include <string_view>

namespace aoc::world {

class LootQuestState {
public:
    /// Both must outlive this object, which holds no state of its own.
    LootQuestState(const StoryQuestCatalog& catalog, const StoryQuestBook& book) : catalog_(catalog), book_(book) {}

    /// The record name of the objective this server runs for the one a table names: the zLegacy twin of the one name
    /// listed as approved, the name itself for every other.
    static std::string_view served_name(std::string_view asked);

    /// Whether the objective `objective` of a quest the looter has running is in `state` ("EObjectiveState::Active").
    /// False for an objective of no running quest. Nothing for a state this server does not answer.
    std::optional<bool> objective_state_equals(std::string_view objective, std::string_view state) const;

private:
    const StoryQuestCatalog& catalog_;
    const StoryQuestBook& book_;
};

}  // namespace aoc::world
