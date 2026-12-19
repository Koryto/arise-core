#include "world/quest_object_gate.h"

#include <string_view>

namespace aoc::world {

namespace {

/// Whether `serve` is active in `player`'s story quests: woken and neither succeeded nor failed -- what the quest engine
/// counts progress on (`StoryObjectiveState::counting`). The same three questions a dialogue's ObjectiveState criterion asks.
bool objective_is_active(const DialogueContext& player, const QuestObjectServe& serve) {
    if (!player.objective_state) return false;
    const auto ask = [&](std::string_view query) { return player.objective_state(serve.quest, serve.objective, query); };
    return ask("Active") == 1 && ask("Completed") == 0 && ask("Failed") == 0;
}

}  // namespace

bool quest_object_waits_for_objective(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                      const QuestObjectInput& input) {
    // It serves objectives, and nothing but Collect ones: the items it gives are what such an objective counts when it wakes.
    if (o.serves.empty()) return false;
    for (const auto& serve : o.serves)
        if (serve.type != "Collect") return false;
    // Retail's own gate, where the data has one: the input's GameplayRequirements, the PID's predicates.
    if (input.requirement) return false;
    if (const auto* pid = catalog.pid(input.pid))
        if (!pid->visible_predicate.empty() || !pid->active_predicate.empty()) return false;
    // It hands the item out itself, and does not leave that to a dialogue: a dialogue's choices ask the quest (the lost
    // parcels' "Take the parcel" is offered while Safe, Fast, Sure is active and its Collect is not complete).
    if (quest_object_gift(catalog, o, input).empty()) return false;
    for (const auto* response : catalog.responses_of(o, input))
        if (response->type == "OpenDialogueV2") return false;
    return true;
}

std::optional<QuestObjectServe> quest_object_idle_objective(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                                            const QuestObjectInput& input, const DialogueContext& player) {
    if (!quest_object_waits_for_objective(catalog, o, input)) return std::nullopt;
    for (const auto& serve : o.serves)
        if (objective_is_active(player, serve)) return std::nullopt;
    return o.serves.front();
}

bool quest_object_input_visible(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                const QuestObjectInput& input, const DialogueContext& player) {
    const auto passes = quest_object_input_passes(input, player);
    return passes && *passes && !quest_object_idle_objective(catalog, o, input, player);
}

}  // namespace aoc::world
