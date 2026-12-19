#pragma once
// When a quest object that hands out a quest's item may be used (#46 round 5, step 7).
//
// The Conclave's trunk (SQ_0074_CultistLocker) gave Sevrin's Locked Journal at every press, with the camp's defenders
// alive and before the key was found. Retail's exported data carries no gate for it: the placement serves the
// Collect objective "05 Collect Cultist Journal" (design/quest-objects.json `serves`), its input has no requirement, its PID
// (CSQ_PID_0074_RVR_CultistLocker_NOTUSED) no visible or active predicate, its actor def's interactOn is a plain GiveItem of
// CSQ_RWD_0074_RVR_GiveItem_CultistJournal_Locked (no predicate), and the set that stands it is turned on by no quest action.
// The gate is therefore OUR reading of the quest, not an export: objective 05's text says "I found a key on the body of the
// cultist leader. I should investigate what it opens..." and 06's "The key opened a trunk...", and the items the trunk gave
// early were counted when 05 woke ("(4 held)", the round's server log, 19:53:53). Where retail does gate such a pick-up it
// does it in the PID's ActivePredicate, as a story objective's state (CSQ_PID_0072_RVR_CultistClue:
// `Player_ObjectiveStateEquals(..., EObjectiveState::Active)`, design/quest-objects.json), which this reading copies.
//
// The rule: an object that hands the item out itself -- its use gives something (`quest_object_gift`) and opens no dialogue --
// and serves nothing but Collect objectives, with no requirement of its own on the input and no predicate on the PID, is used
// only while one of the objectives it serves is active for the presser: woken and neither succeeded nor failed
// (`StoryObjectiveState::counting`). Its placements and why the rest are left alone: docs/starter-quests.md "Quest objects
// that wait for their objective".
#include "world/dialogue_requirements.h"
#include "world/quest_objects.h"

#include <optional>

namespace aoc::world {

/// Whether the use of `o` through `input` waits for an objective it serves: the rule above, read from the placement and the
/// input alone. The same for every presser; `quest_object_idle_objective` asks the one in front of the object.
bool quest_object_waits_for_objective(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                      const QuestObjectInput& input);

/// The objective that keeps `player` from using `o` through `input` now: the first one it serves, when the use waits for an
/// objective (`quest_object_waits_for_objective`) and none it serves is active in `player`'s story quests. Nothing when the use
/// does not wait or one is active. A context that answers no objective state counts as none active.
std::optional<QuestObjectServe> quest_object_idle_objective(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                                            const QuestObjectInput& input, const DialogueContext& player);

/// Whether `player` sees the prompt for `o`'s `input`: the input's own GameplayRequirements pass
/// (`quest_object_input_passes`) and no Collect objective the use waits for is idle (`quest_object_idle_objective`).
bool quest_object_input_visible(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                const QuestObjectInput& input, const DialogueContext& player);

}  // namespace aoc::world
