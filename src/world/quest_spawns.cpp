#include "world/quest_spawns.h"

#include <fmt/format.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace aoc::world {

std::string QuestSpawns::activate(uint64_t set, bool creatures, const std::string& owner) {
    return apply(set, owner, true, creatures);
}

std::string QuestSpawns::deactivate(uint64_t set, const std::string& owner) { return apply(set, owner, false, true); }

std::string QuestSpawns::drop_owner(const std::string& owner) {
    std::string said;
    if (owner.empty()) return said;
    // The sets first: deactivating one erases it from `active_`.
    std::vector<uint64_t> sets;
    for (auto it = active_.lower_bound(std::make_pair(owner, uint64_t(0))); it != active_.end() && it->first == owner; ++it)
        sets.push_back(it->second);
    for (const auto set : sets) said += (said.empty() ? "" : "; ") + deactivate(set, owner);
    return said;
}

void QuestSpawns::forget_stood(const std::string& owner, uint64_t set) {
    if (owner.empty()) return;
    for (auto it = stood_.begin(); it != stood_.end();)
        it = (std::get<0>(*it) == owner && std::get<1>(*it) == set) ? stood_.erase(it) : std::next(it);
}

void QuestSpawns::forget_stood(const std::string& owner, const StoryQuest& quest) {
    for (const auto set : story_quest_spawn_sets(quest)) forget_stood(owner, set);
}

std::string QuestSpawns::apply(uint64_t set, const std::string& owner, bool activate, bool with_creatures) {
    const char* const action = activate ? "ActivateSpawns" : "DeactivateSpawns";
    const auto key = std::make_pair(owner, set);
    const bool was_active = active_.count(key) > 0;
    if (set && activate) active_.insert(key);
    else active_.erase(key);
    if (!activate) forget_stood(owner, set);
    // A character's own set stands each member once while it is on: the second ActivateSpawns of the Glyphs' ambush (05's
    // sigil after 06's start) must not bring back the cultists killed in between. A shared set re-stands (the Last Moot 03).
    const bool once = activate && with_creatures && !owner.empty();
    size_t not_again = 0;
    std::string objects, creatures;
    size_t object_count = 0, creature_count = 0, held_back = 0;
    for (const auto& object : catalog_.objects()) {
        if (!set || object.spawned_by != set) continue;
        if (activate) sink_.stand_object(object, owner);
        else sink_.remove_object(object, owner);
        objects += (objects.empty() ? "" : ", ") + (object.name.empty() ? object.record : object.name);
        ++object_count;
    }
    for (const auto& creature : catalog_.creatures()) {
        if (!set || creature.spawned_by != set) continue;
        if (activate && !with_creatures) {   // a restored set whose creatures no running objective counts
            ++held_back;
            continue;
        }
        if (once) {
            if (!stood_.emplace(owner, set, creature.spawn, creature.index).second) {
                ++not_again;
                continue;
            }
        }
        if (activate) sink_.stand_creature(creature, owner);
        else sink_.remove_creature(creature, owner);
        creatures += (creatures.empty() ? "" : ", ") + creature.record;
        ++creature_count;
    }
    if (!object_count && !creature_count && !held_back && !not_again)
        return fmt::format("{} {:#x}: names nothing this server places; nothing {}", action, set,
                           activate ? "stands" : "goes");
    const char* const note = was_active != activate ? "" : activate ? " (active already)" : " (not active)";
    // The character's own set says so; the log line names the character already (GameServer's "[Quest] <who> (<why>)").
    const char* const own = owner.empty() ? "" : " (the character's own)";
    auto text = fmt::format("{} {:#x}{}{}: {} {} object(s){}, {} creature(s){}", action, set, own, note,
                            activate ? "stands" : "removes", object_count, objects.empty() ? "" : " (" + objects + ")",
                            creature_count, creatures.empty() ? "" : " (" + creatures + ")");
    if (not_again)
        text += fmt::format("; {} creature(s) stood since the set was turned on, not stood again", not_again);
    if (held_back) text += fmt::format("; {} creature(s) not stood: no running objective counts their kill", held_back);
    return text;
}

namespace {

/// A set as the replay tells them apart: (instanced, set). The character's own set and the shared one of the same id are
/// two states (QuestSpawns keeps them apart by owner); the loader stamps every action that names a set alike
/// (StoryQuestCatalog::stamp_own_spawn_sets), so a catalog names no set both ways.
using ReplayKey = std::pair<bool, uint64_t>;

/// What the replay of one quest has done to the sets so far: the last action that names a set decides it, and the order
/// they were first named in is the order they come back in.
struct SpawnReplay {
    std::vector<ReplayKey> order;
    std::map<ReplayKey, bool> on;

    void run(const std::vector<StoryAction>& actions) {
        for (const auto& action : actions) {
            const bool activate = action.type == "ActivateSpawns";
            if (!activate && action.type != "DeactivateSpawns") continue;
            for (const auto set : action.spawns) {
                if (!set) continue;   // 0 is no set (QuestSpawns::apply)
                const ReplayKey key{action.instanced, set};
                if (!on.count(key)) order.push_back(key);
                on[key] = activate;
            }
        }
    }
};

}  // namespace

std::vector<uint64_t> story_quest_spawn_sets(const StoryQuest& quest) {
    std::vector<uint64_t> sets;
    for_each_spawn_action(quest, [&sets](const StoryAction& action) {
        for (const auto set : action.spawns)
            if (set && std::find(sets.begin(), sets.end(), set) == sets.end()) sets.push_back(set);
    });
    return sets;
}

std::vector<RestoredSpawn> story_spawns_restored(const StoryQuestBook& book, const StoryQuestCatalog& catalog,
                                                 const QuestObjectCatalog& objects, const std::string& character) {
    std::vector<RestoredSpawn> out;
    std::set<ReplayKey> returned;
    for (const auto& instance : book.active()) {
        if (instance.status != StoryQuestStatus::Active) continue;
        const auto* quest = catalog.quest(instance.quest);
        if (!quest) continue;
        SpawnReplay replay;
        // Every start first: an objective's start runs inside the success of the one before it, ahead of that success's
        // own actions (StoryQuestBook::after_success), so the catalog order of starts, then successes, is the live order.
        for (const auto& objective : quest->objectives) {
            const auto* state = instance.objective(objective.id);
            if (state && state->started) replay.run(objective.on_start);
        }
        for (const auto& objective : quest->objectives) {
            const auto* state = instance.objective(objective.id);
            if (!state) continue;
            if (state->succeeded) replay.run(objective.on_success);
            else if (state->failed) replay.run(objective.on_failure);
        }
        for (const auto& key : replay.order) {
            const auto [instanced, set] = key;
            if (!replay.on[key] || !returned.insert(key).second) continue;
            // Its creatures stand again only for a book that has a running objective to count their kill.
            bool creatures = false;
            for (const auto& creature : objects.creatures())
                if (creature.spawned_by == set && book.counts_kill(catalog, creature.spawn)) creatures = true;
            out.push_back(
                {{set, true, quest->name + "'s running objectives, replayed on login", instanced, character}, creatures});
        }
    }
    return out;
}

}  // namespace aoc::world
