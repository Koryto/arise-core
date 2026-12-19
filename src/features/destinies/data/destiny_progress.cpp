#include "features/destinies/data/destiny_progress.h"

#include <algorithm>
#include <cctype>

namespace aoc::destinies {

namespace {

using Kind = DestinyEvent::Kind;
using Type = DestinyRule::Type;

bool same_text(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

bool one_of(const std::vector<std::string>& list, const std::string& value) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& entry) { return same_text(entry, value); });
}

bool has_tag(const std::vector<std::string>& names, const std::string& wanted) {
    return std::any_of(names.begin(), names.end(), [&](const std::string& name) {
        return name == wanted || (name.size() > wanted.size() && name.compare(0, wanted.size(), wanted) == 0 && name[wanted.size()] == '.');
    });
}

bool one_of(const std::vector<uint64_t>& list, uint64_t value) { return list.empty() || std::find(list.begin(), list.end(), value) != list.end(); }

}  // namespace

int32_t DestinyProgress::target(const TaskLeaf& leaf) {
    switch (leaf.rule.type) {
    case Type::Variable: return leaf.rule.min;
    case Type::Level:
    case Type::Certification:
    case Type::Fed: return 1;
    default: return leaf.count;
    }
}

bool DestinyProgress::tags_match(const TagQuery& query, const std::vector<std::string>& names) {
    if (query.empty()) return true;
    const auto matched = [&](const std::string& tag) { return has_tag(names, tag); };
    return query.all ? std::all_of(query.names.begin(), query.names.end(), matched) : std::any_of(query.names.begin(), query.names.end(), matched);
}

bool DestinyProgress::counts_for(const TaskLeaf& leaf, const DestinyEvent& event) {
    const auto& rule = leaf.rule;
    switch (rule.type) {
    case Type::Kill: return event.kind == Kind::Kill && (!rule.elite || event.elite);
    case Type::Gather:
        return event.kind == Kind::Gather && (rule.ids.empty() || one_of(rule.ids, event.profession)) && tags_match(rule.tags, event.tags) &&
               (rule.strings.empty() || one_of(rule.strings, event.rarity));
    case Type::Collect:
        return event.kind == Kind::Collect && same_text(rule.mode, event.mode) && one_of(rule.ids, event.id) && tags_match(rule.tags, event.tags) &&
               (rule.strings.empty() || one_of(rule.strings, event.rarity));
    case Type::Ability:
        if (event.kind != Kind::Ability || (rule.in_combat && !event.in_combat) || !one_of(rule.ids, event.id)) return false;
        // The ability must carry every required tag; a rule that names abilities and no tags asks for none.
        return std::all_of(rule.strings.begin(), rule.strings.end(), [&](const std::string& tag) { return has_tag(event.tags, tag); });
    case Type::CompleteQuest: return event.kind == Kind::CompleteQuest && (rule.strings.empty() || one_of(rule.strings, event.name));
    case Type::TurnInCrate: return event.kind == Kind::TurnInCrate && one_of(rule.ids, event.id);
    case Type::SkillTree: return event.kind == Kind::SkillTree && one_of(rule.ids, event.id);
    case Type::Interact: return event.kind == Kind::Interact && one_of(rule.ids, event.id);
    case Type::Notify: return event.kind == Kind::Notify && same_text(rule.name, event.name);
    case Type::Level: return event.kind == Kind::Level;
    case Type::Certification: return event.kind == Kind::Certification && same_text(rule.name, event.name);
    case Type::Variable: return event.kind == Kind::Variable && same_text(rule.name, event.name);
    case Type::Fed: return false;
    }
    return false;
}

CharacterDestinies DestinyProgress::fresh(const DestinyCatalog& catalog, const std::function<DestinyGuid()>& new_guid, double now) {
    CharacterDestinies out;
    for (const auto& track : catalog.tracks()) {
        TrackState state;
        state.instance = new_guid();
        state.started_at = now;
        state.milestone_at.assign(track.milestones.size(), -1.0);
        for (const auto& task : track.tasks) {
            TaskState t;
            t.instance = new_guid();
            t.counts.assign(task.leaves.size(), 0);
            state.tasks.push_back(std::move(t));
        }
        out.tracks.push_back(std::move(state));
    }
    return out;
}

bool DestinyProgress::fits(const DestinyCatalog& catalog, const CharacterDestinies& state) {
    if (state.tracks.size() != catalog.tracks().size()) return false;
    for (size_t i = 0; i < state.tracks.size(); ++i) {
        const auto& track = catalog.tracks()[i];
        const auto& s = state.tracks[i];
        if (s.tasks.size() != track.tasks.size() || s.milestone_at.size() != track.milestones.size()) return false;
        for (size_t t = 0; t < s.tasks.size(); ++t)
            if (s.tasks[t].counts.size() != track.tasks[t].leaves.size() || track.tasks[t].leaves.size() > 31) return false;
    }
    return true;
}

DestinyChange DestinyProgress::apply(const DestinyCatalog& catalog, CharacterDestinies& state, const DestinyEvent& event, double now) {
    DestinyChange change;
    for (size_t ti = 0; ti < catalog.tracks().size() && ti < state.tracks.size(); ++ti) {
        const auto& track = catalog.tracks()[ti];
        auto& track_state = state.tracks[ti];
        for (size_t ki = 0; ki < track.tasks.size(); ++ki) {
            const auto& task = track.tasks[ki];
            auto& task_state = track_state.tasks[ki];
            if (task_state.completed) continue;
            bool touched = false;
            for (size_t li = 0; li < task.leaves.size(); ++li) {
                const auto& leaf = task.leaves[li];
                if (task_state.done(li) || !counts_for(leaf, event)) continue;
                const int32_t goal = target(leaf);
                int32_t& count = task_state.counts[li];
                bool met = false;
                if (leaf.rule.type == Type::Level || leaf.rule.type == Type::Certification) {
                    met = event.value >= leaf.rule.min;
                } else {
                    const int32_t before = count;
                    count = event.absolute ? std::max(count, event.amount) : count + event.amount;
                    met = count >= goal;
                    if (met) count = goal;
                    touched = touched || count != before;
                }
                if (!met) continue;
                touched = true;
                task_state.done_mask |= 1u << li;
                task_state.counts[li] = leaf.rule.type == Type::Variable ? goal : leaf.count;
                // The apprentice rules succeed the one leaf the panel shows.
                if (leaf.feeds)
                    for (size_t other = 0; other < task.leaves.size(); ++other)
                        if (task.leaves[other].id == leaf.feeds && !task_state.done(other)) {
                            task_state.done_mask |= 1u << other;
                            task_state.counts[other] = task.leaves[other].count;
                        }
            }
            if (!touched) continue;
            change.touched.push_back({ti, ki});
            bool required_met = true;
            for (size_t li = 0; li < task.leaves.size(); ++li) required_met = required_met && (task.leaves[li].optional || task_state.done(li));
            if (!required_met) continue;
            task_state.completed = true;
            task_state.completed_at = now;
            ++track_state.reward;
            change.completed.push_back({ti, ki});
            for (size_t mi = 0; mi < track.milestones.size(); ++mi)
                if (track_state.milestone_at[mi] < 0 && track_state.reward >= track.milestones[mi].threshold) {
                    track_state.milestone_at[mi] = now;
                    change.milestones.push_back({ti, mi});
                }
        }
    }
    return change;
}

}  // namespace aoc::destinies
