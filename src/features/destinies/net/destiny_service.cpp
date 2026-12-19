#include "features/destinies/net/destiny_service.h"

#include "protocol/emit/callout_codec.h"
#include "util/random_hex.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace aoc::destinies {

namespace emit = aoc::protocol::emit;

const DestinyCatalog& DestinyService::catalog() {
    if (!catalog_) {
        try {
            catalog_ = DestinyCatalog::load(sink_.design_directory() / "destinies.json");
        } catch (const std::exception& ex) {
            spdlog::warn("[Destinies] design/destinies.json unavailable ({}); no track is known", ex.what());
            catalog_ = DestinyCatalog{};
        }
    }
    return *catalog_;
}

std::string DestinyService::guid_hex(const DestinyGuid& guid) {
    char text[33];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

std::optional<DestinyGuid> DestinyService::guid_from_hex(const std::string& text) {
    if (text.size() != 32) return std::nullopt;
    DestinyGuid out{};
    for (size_t word = 0; word < 4; ++word) {
        uint32_t value = 0;
        for (size_t i = 0; i < 8; ++i) {
            const char c = text[word * 8 + i];
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) return std::nullopt;
            value = value << 4 | static_cast<uint32_t>(digit);
        }
        out[word] = value;
    }
    return out;
}

DestinyGuid DestinyService::new_guid() const {
    // 128 random bits; random_hex never gives four zero words.
    return *guid_from_hex(aoc::util::random_hex(32));
}

const CharacterDestinies* DestinyService::progress_of(const std::string& client_key) const {
    const auto it = entries_.find(client_key);
    return it == entries_.end() ? nullptr : &it->second.progress;
}

std::vector<DestinyTrackClientData> DestinyService::client_data(const CharacterDestinies& progress, const std::vector<DestinyTrackData>& requested) {
    const auto& tracks = catalog();
    std::vector<DestinyTrackClientData> out;
    for (const auto& request : requested) {
        const auto* track = tracks.by_root(request.quest.guid);
        if (!track) continue;
        const auto& state = progress.tracks.at(static_cast<size_t>(track - tracks.tracks().data()));
        DestinyTrackClientData entry;
        entry.quest = {track->root_quest.id, tracks.quest_type(), {}};
        entry.instance = state.instance;
        entry.completed = state.reward;
        entry.total = track->total;
        entry.active = true;
        out.push_back(std::move(entry));
    }
    return out;
}

DestinyMilestoneRewards DestinyService::milestone_rewards(const DestinyTrack& track, const TrackState* state) {
    const auto& tracks = catalog();
    DestinyMilestoneRewards out;
    out.track_quest = track.root_quest.id;
    const auto created = emit::CalloutCodec::ticks_of(std::chrono::system_clock::now());
    for (size_t m = 0; m < track.milestones.size(); ++m) {
        const auto& milestone = track.milestones[m];
        DestinyQuestPreview preview;
        preview.completed_already = state && (state->milestones_paid >> m & 1) != 0;
        preview.quest.guid = milestone.quest.id;
        preview.quest.type = tracks.quest_type();
        if (milestone.quest_fname) {
            preview.quest.name.hardcoded = false;
            preview.quest.name.text = *milestone.quest_fname;
        }
        for (const auto& item : milestone.items) {
            emit::PlainItemWireState wire;
            wire.instance.id = aoc::util::random_hex(32);
            wire.instance.variant.item_id = item.item;
            wire.instance.quantity = item.quantity;
            wire.quantity = item.quantity;
            wire.quality = item.quality;
            wire.creation_time = created;
            wire.durability = sink_.item_facts(item.item, item.quality).durability;
            preview.reward.items.push_back(std::move(wire));
        }
        preview.reward.source_tables.push_back({milestone.reward_table.id, tracks.reward_table_type()});
        out.previews.push_back(std::move(preview));
    }
    return out;
}

// ---- the character's progress ---------------------------------------------------------------------------------------

void DestinyService::adopt(Entry& entry, const StoredDestinies& stored, double now) {
    const auto& tracks = catalog().tracks();
    std::vector<bool> track_stored(tracks.size(), false);
    std::vector<std::vector<bool>> task_stored;
    for (const auto& track : tracks) task_stored.emplace_back(track.tasks.size(), false);
    for (const auto& row : stored.tracks) {
        const auto* track = catalog().by_root(row.track_quest);
        const auto guid = guid_from_hex(row.instance);
        if (!track || !guid || row.milestone_at.size() != track->milestones.size()) {
            spdlog::warn("[Destinies] {}: a stored track row (quest {:#x}) does not fit the design data; it is made new", entry.character, row.track_quest);
            continue;
        }
        const auto index = static_cast<size_t>(track - tracks.data());
        auto& state = entry.progress.tracks[index];
        state.instance = *guid;
        state.blacklisted = row.blacklisted;
        state.started_at = row.started_at;
        state.reward = row.reward;
        state.milestone_at = row.milestone_at;
        state.milestones_paid = row.milestones_paid;
        track_stored[index] = true;
    }
    for (const auto& row : stored.tasks) {
        bool found = false;
        for (size_t t = 0; t < tracks.size() && !found; ++t)
            for (size_t k = 0; k < tracks[t].tasks.size() && !found; ++k) {
                if (tracks[t].tasks[k].quest.id != row.task_quest) continue;
                found = true;
                const auto guid = guid_from_hex(row.instance);
                if (!guid || row.counts.size() != tracks[t].tasks[k].leaves.size()) {
                    spdlog::warn("[Destinies] {}: a stored task row (quest {:#x}) does not fit the design data; it is made new", entry.character, row.task_quest);
                    break;
                }
                auto& task = entry.progress.tracks[t].tasks[k];
                task.instance = *guid;
                task.counts = row.counts;
                task.done_mask = row.done_mask;
                task.completed = row.completed_at >= 0;
                task.completed_at = row.completed_at;
                task.paid = row.paid;
                task_stored[t][k] = true;
            }
    }
    for (size_t t = 0; t < tracks.size(); ++t) {
        auto& state = entry.progress.tracks[t];
        if (!track_stored[t]) entry.dirty_tracks.insert(t);
        for (size_t k = 0; k < tracks[t].tasks.size(); ++k)
            if (!task_stored[t][k]) entry.dirty_tasks.insert({t, k});
        // The track's numbers follow its tasks: Destiny_Reward is the tasks completed, a milestone is reached once its threshold is.
        const auto completed = static_cast<int32_t>(std::count_if(state.tasks.begin(), state.tasks.end(), [](const TaskState& task) { return task.completed; }));
        if (completed != state.reward) {
            if (track_stored[t]) spdlog::warn("[Destinies] {}: {} stores Destiny_Reward {} for {} tasks done; the tasks are right", entry.character, tracks[t].name, state.reward, completed);
            state.reward = completed;
            entry.dirty_tracks.insert(t);
        }
        for (size_t m = 0; m < tracks[t].milestones.size(); ++m)
            if (state.milestone_at[m] < 0 && state.reward >= tracks[t].milestones[m].threshold) {
                state.milestone_at[m] = now;
                entry.dirty_tracks.insert(t);
            }
    }
}

DestinyService::Entry* DestinyService::entry_of(const std::string& client_key) {
    if (const auto it = entries_.find(client_key); it != entries_.end()) return &it->second;
    const auto character = sink_.character_id(client_key);
    if (character.empty() || catalog().tracks().empty()) return nullptr;
    const double now = sink_.now_seconds();
    if (const auto retry = retry_at_.find(client_key); retry != retry_at_.end() && now < retry->second) return nullptr;
    Entry entry;
    entry.character = character;
    entry.progress = DestinyProgress::fresh(catalog(), [this] { return new_guid(); }, now);
    if (auto* repository = sink_.repository()) {
        try {
            adopt(entry, repository->load(character), now);
        } catch (const std::exception& ex) {
            retry_at_[client_key] = now + 30;
            spdlog::warn("[Destinies] {}'s progress could not be read ({}); tried again in 30 s", client_key, ex.what());
            return nullptr;
        }
    } else {
        if (!memory_only_logged_) spdlog::warn("[Destinies] no database is configured: the progress lasts as long as the connection");
        memory_only_logged_ = true;
    }
    retry_at_.erase(client_key);
    auto& slot = entries_[client_key] = std::move(entry);
    // What is already true of the character counts now (its level, its tiers, the quests it has completed).
    for (const auto& event : sink_.standing(client_key)) apply(client_key, slot, event);
    flush(client_key, slot);
    return &slot;
}

void DestinyService::mark(Entry& entry, const DestinyChange& change) {
    for (const auto& t : change.touched) entry.dirty_tasks.insert({t.track, t.task});
    for (const auto& t : change.completed) entry.dirty_tracks.insert(t.track);
    for (const auto& m : change.milestones) entry.dirty_tracks.insert(m.track);
}

bool DestinyService::flush(const std::string& client_key, Entry& entry) {
    if (entry.dirty_tracks.empty() && entry.dirty_tasks.empty()) return true;
    auto* repository = sink_.repository();
    if (!repository) {
        entry.dirty_tracks.clear();
        entry.dirty_tasks.clear();
        return true;
    }
    std::vector<DestinyTrackRow> track_rows;
    std::vector<DestinyTaskRow> task_rows;
    for (const auto t : entry.dirty_tracks) track_rows.push_back(track_row(t, entry.progress.tracks[t]));
    for (const auto& [t, k] : entry.dirty_tasks) task_rows.push_back(task_row(t, k, entry.progress.tracks[t].tasks[k]));
    try {
        repository->save(entry.character, track_rows, task_rows);
    } catch (const std::exception& ex) {
        entry.flush_at = sink_.now_seconds() + 30;
        spdlog::warn("[Destinies] {}'s progress could not be stored ({}); {} track and {} task rows wait, tried again in 30 s", client_key, ex.what(),
                     track_rows.size(), task_rows.size());
        return false;
    }
    entry.dirty_tracks.clear();
    entry.dirty_tasks.clear();
    return true;
}

DestinyTrackRow DestinyService::track_row(size_t track, const TrackState& state) {
    return {catalog().tracks()[track].root_quest.id, guid_hex(state.instance), state.blacklisted, state.started_at, state.reward, state.milestone_at,
            state.milestones_paid};
}

DestinyTaskRow DestinyService::task_row(size_t track, size_t task, const TaskState& state) {
    return {catalog().tracks()[track].tasks[task].quest.id, guid_hex(state.instance), state.counts, state.done_mask,
            state.completed ? state.completed_at : -1.0, state.paid};
}

RewardFor DestinyService::reward_for() {
    return [this](const DestinyTask& task, const TaskState& state) {
        aoc::protocol::emit::RewardInstanceWire shown;
        if (task.reward_table.id)
            if (auto rolled = sink_.quest_reward({task.reward_table.id}, state.instance)) shown = std::move(*rolled);
        return shown;
    };
}

// ---- payment --------------------------------------------------------------------------------------------------------

void DestinyService::pay_due(const std::string& client_key, Entry& entry) {
    const double now = sink_.now_seconds();
    if (now < entry.pay_at || !sink_.in_world(client_key)) return;
    const auto& tracks = catalog().tracks();
    bool refused = false;
    // The marker is set before the sink is asked, so the rows it stores carry it; a refusal puts it back.
    const auto ask = [&](DestinyPayment payment) {
        payment.tell = !entry.refusal_told;
        const auto why = sink_.pay(client_key, payment);
        if (!why) {
            entry.refusal_told = false;
            return true;
        }
        refused = true;
        entry.refusal_told = true;
        spdlog::info("[Destinies] {}: {} waits for its reward: {}", client_key, payment.what, *why);
        return false;
    };
    for (size_t t = 0; t < tracks.size(); ++t) {
        auto& state = entry.progress.tracks[t];   // a milestone is not paid here: it waits for its Claim (on_claim)
        for (size_t k = 0; k < tracks[t].tasks.size(); ++k) {
            auto& task = state.tasks[k];
            if (!task.completed || task.paid) continue;
            task.paid = true;
            if (!tracks[t].tasks[k].reward_table.id) {   // a quest that names no table pays nothing
                entry.dirty_tasks.insert({t, k});
                continue;
            }
            DestinyPayment payment;
            payment.what = tracks[t].name + ": " + tracks[t].tasks[k].title;
            payment.tables = {tracks[t].tasks[k].reward_table.id};
            payment.tasks = {task_row(t, k, task)};
            if (ask(std::move(payment))) {
                entry.dirty_tasks.erase(std::make_pair(t, k));
                // Retail queues this toast with the completion (frame 264); without it the task's reward reads as loot of whatever the player did last.
                if (!sink_.send_callout(client_key, DestinyQuestWire::objective_toast()))
                    spdlog::warn("[Destinies] {}: the objective toast for {} could not be sent", client_key, tracks[t].tasks[k].title);
            } else task.paid = false;
        }
    }
    if (refused) entry.pay_at = now + 20;
}

// ---- the panel ------------------------------------------------------------------------------------------------------

void DestinyService::show_track(const std::string& client_key, Entry& entry, size_t track) {
    const auto items = DestinyQuestWire::track_items(catalog(), track, entry.progress, reward_for(), created_now());
    const bool sent = sink_.send_quest_items(client_key, items, {});
    spdlog::info("[Destinies] {} shows {}: the track quest and {} more quests, running tasks and milestones waiting for their Claim (fields 2 and 4 {})",
                 client_key, catalog().tracks()[track].name, items.size() - 1, sent ? "sent" : "NOT sent");
}

void DestinyService::hide_track(const std::string& client_key, Entry& entry, size_t track) {
    const auto& state = entry.progress.tracks[track];
    std::vector<QuestGuid> removed;
    if (sink_.holds_quest(client_key, state.instance)) removed.push_back(state.instance);
    for (const auto& task : state.tasks)
        if (!task.completed && sink_.holds_quest(client_key, task.instance)) removed.push_back(task.instance);
    for (size_t m = 0; m < state.milestone_at.size(); ++m)
        if (const auto instance = DestinyQuestWire::milestone_instance(state.instance, m); sink_.holds_quest(client_key, instance)) removed.push_back(instance);
    if (removed.empty()) return;
    const bool sent = sink_.send_quest_items(client_key, {}, removed);
    spdlog::info("[Destinies] {} hides {}: {} quests taken off the panel (fields 2 and 4 {})", client_key, catalog().tracks()[track].name, removed.size(),
                 sent ? "sent" : "NOT sent");
}

void DestinyService::tell_panel(const std::string& client_key, Entry& entry, const DestinyChange& change) {
    const auto& tracks = catalog().tracks();
    std::set<size_t> touched;
    for (const auto& t : change.touched) touched.insert(t.track);
    for (const auto track : touched) {
        auto& state = entry.progress.tracks[track];
        std::vector<size_t> reached;
        for (const auto& m : change.milestones)
            if (m.track == track) reached.push_back(m.task);
        if (state.blacklisted) {
            std::vector<size_t> done;
            for (const auto& c : change.completed)
                if (c.track == track) done.push_back(c.task);
            tell_blacklisted(client_key, entry, track, done, reached);
            continue;
        }
        if (!sink_.holds_quest(client_key, state.instance)) continue;
        std::vector<DestinyQuestItem> items;
        std::vector<QuestGuid> removed;
        const bool completed_here = std::any_of(change.completed.begin(), change.completed.end(), [&](const DestinyChange::Task& c) { return c.track == track; });
        // A completed task changes the track quest (its objective, Destiny_Reward, a milestone) and its own instance goes; a counted one changes only its own.
        if (completed_here) items.push_back(DestinyQuestWire::track_quest(catalog(), tracks[track], state));
        // A milestone reached is a quest completed and waiting for its Claim, next to the track.
        for (const auto m : reached) items.push_back(DestinyQuestWire::milestone_quest(catalog(), tracks[track], m, state, created_now()));
        for (const auto& t : change.touched) {
            if (t.track != track) continue;
            const auto& task = state.tasks[t.task];
            if (task.completed) {
                if (sink_.holds_quest(client_key, task.instance)) removed.push_back(task.instance);
            } else {
                items.push_back(DestinyQuestWire::task_quest(catalog(), tracks[track].tasks[t.task], state, task, reward_for()));
            }
        }
        if (!sink_.send_quest_items(client_key, items, removed))
            spdlog::warn("[Destinies] {}: the panel of {} could not be updated", client_key, tracks[track].name);
    }
}

uint64_t DestinyService::created_now() const { return emit::CalloutCodec::ticks_of(std::chrono::system_clock::now()); }

// A track the player has not selected is not in the quest cache. Only unclaimed milestones are sent as 215 ClientReceiveBlacklistedQuestCompletion
// (frames 324/326 of reference trace): the client's 215 handler (AAoCPlayerController::ClientReceiveBlacklistedQuestCompletion,
// exe protocol-ref) unconditionally calls UAoCHUD::AddPendingDestinyReward (protocol-ref) for any non-root/non-track Destiny quest, and only milestone
// ClaimButton clicks (UDestinies::HandleClaimButtonClicked, protocol-ref) remove entries from HUD+0x2040. Auto-paid tasks have no Claim button, so sending
// 215 for a task pins an unclaimable GUID into HUD+0x2040 for the entire session (#1371). Completed tasks still replicate their field-4 variables
// alongside the track's so panel progress stays current. The track and root quests' own 215s (frame 325) are not sent.
void DestinyService::tell_blacklisted(const std::string& client_key, Entry& entry, size_t track, const std::vector<size_t>& tasks,
                                      const std::vector<size_t>& milestones) {
    // Before the first upkeep in the world the client has nothing to attach it to; that upkeep sends every milestone still waiting.
    if (!entry.synced || !sink_.in_world(client_key)) return;
    const auto& def = catalog().tracks()[track];
    const auto& state = entry.progress.tracks[track];
    std::vector<DestinyQuestItem> variables;
    for (const auto k : tasks) variables.push_back(DestinyQuestWire::task_quest(catalog(), def.tasks[k], state, state.tasks[k]));
    for (const auto m : milestones) {
        if (!DestinyQuestWire::unclaimed(state, m)) continue;
        const auto item = DestinyQuestWire::milestone_quest(catalog(), def, m, state, created_now());
        const auto wire = DestinyQuestWire::blacklisted_completion(item.quest, state.instance, def.milestones[m].objective.id);
        const bool sent = sink_.send_controller_rpc(client_key, DestinyCodec::kClientReceiveBlacklistedQuestCompletion, DestinyCodec::blacklisted_completion(wire));
        spdlog::info("[Destinies] {}: a milestone waiting for its Claim of {} (blacklisted) told as 215 {}", client_key, def.name, sent ? "sent" : "NOT sent");
        variables.push_back(item);
    }
    if (variables.empty()) return;
    variables.push_back(DestinyQuestWire::track_quest(catalog(), def, state));
    if (!sink_.send_quest_variables(client_key, variables, {})) spdlog::warn("[Destinies] {}: the variables of {} could not be sent", client_key, def.name);
}

// ---- the Claim ------------------------------------------------------------------------------------------------------

bool DestinyService::on_claim(const std::string& client_key, const QuestGuid& instance) {
    const auto it = entries_.find(client_key);
    if (it == entries_.end()) return false;
    const auto& tracks = catalog().tracks();
    for (size_t t = 0; t < tracks.size(); ++t)
        for (size_t m = 0; m < tracks[t].milestones.size(); ++m) {
            if (DestinyQuestWire::milestone_instance(it->second.progress.tracks[t].instance, m) != instance) continue;
            claim(client_key, it->second, t, m);
            return true;
        }
    return false;
}

// 719 for a milestone: its table once, with the bit that says so stored in the transaction that gives the item (the sink's pay), then the quest instance
// goes as a commission's does when it is completed (retail's answer to 719, aoc_tank_everything frames 20135-20157: the item, then the deletes from fields 2/4).
void DestinyService::claim(const std::string& client_key, Entry& entry, size_t track, size_t milestone) {
    const auto& def = catalog().tracks()[track];
    auto& state = entry.progress.tracks[track];
    const auto bit = static_cast<int32_t>(1u << milestone);
    const std::string what = def.name + ": milestone " + std::to_string(def.milestones[milestone].threshold);
    if (state.milestone_at[milestone] < 0) {
        spdlog::warn("[Destinies] {} claims {} which is not reached ({}/{})", client_key, what, state.reward, def.milestones[milestone].threshold);
        return;
    }
    if (state.milestones_paid & bit) {
        spdlog::info("[Destinies] {} claims {} again: already claimed, nothing is given", client_key, what);
        return;
    }
    if (!sink_.in_world(client_key)) return;
    state.milestones_paid |= bit;   // set before the sink is asked, so the row it stores carries it; a refusal puts it back
    DestinyPayment payment;
    payment.what = what;
    payment.tables = {def.milestones[milestone].reward_table.id};
    payment.tracks = {track_row(track, state)};
    payment.tell = !entry.refusal_told;
    if (const auto why = sink_.pay(client_key, payment)) {
        state.milestones_paid &= ~bit;
        entry.refusal_told = true;
        spdlog::info("[Destinies] {} claims {}: it waits: {}", client_key, what, *why);
        return;
    }
    entry.refusal_told = false;
    entry.dirty_tracks.erase(track);
    const auto instance = DestinyQuestWire::milestone_instance(state.instance, milestone);
    const bool shown = sink_.holds_quest(client_key, instance);
    const bool gone = shown ? sink_.send_quest_items(client_key, {}, {instance}) : sink_.send_quest_variables(client_key, {}, {instance});
    spdlog::info("[Destinies] {} claims {}: paid; the quest instance deleted (fields {} {})", client_key, what, shown ? "2 and 4" : "4", gone ? "sent" : "NOT sent");
}

// ---- events ---------------------------------------------------------------------------------------------------------

void DestinyService::apply(const std::string& client_key, Entry& entry, const DestinyEvent& event) {
    const double now = sink_.now_seconds();
    const auto change = DestinyProgress::apply(catalog(), entry.progress, event, now);
    if (!change.any()) return;
    const bool was_clean = entry.dirty_tracks.empty() && entry.dirty_tasks.empty();
    mark(entry, change);
    const auto& tracks = catalog().tracks();
    for (const auto& c : change.completed) {
        const auto& track = tracks[c.track];
        spdlog::info("[Destinies] {} completed \"{}\" ({}): Destiny_Reward {}/{}", client_key, track.tasks[c.task].title, track.name,
                     entry.progress.tracks[c.track].reward, track.total);
    }
    for (const auto& m : change.milestones) {
        const auto& milestone = tracks[m.track].milestones[m.task];
        spdlog::info("[Destinies] {} reached {}'s milestone at {} ({})", client_key, tracks[m.track].name, milestone.threshold, milestone.reward_table.name);
    }
    tell_panel(client_key, entry, change);
    if (!change.completed.empty()) flush(client_key, entry);
    else if (was_clean) entry.flush_at = now + 10;
    pay_due(client_key, entry);
}

void DestinyService::on_event(const std::string& client_key, const DestinyEvent& event) {
    if (auto* entry = entry_of(client_key)) apply(client_key, *entry, event);
}

void DestinyService::on_items(const std::string& client_key, const char* mode, uint64_t item, uint32_t quantity, uint32_t quality) {
    if (quantity == 0) return;
    const auto facts = sink_.item_facts(item, quality);
    DestinyEvent event;
    event.kind = DestinyEvent::Kind::Collect;
    event.mode = mode;
    event.id = item;
    event.amount = static_cast<int32_t>(quantity);
    event.tags = facts.tags;
    event.rarity = facts.rarity;
    on_event(client_key, event);
}

void DestinyService::on_gathered(const std::string& client_key, uint64_t profession, uint64_t item, uint32_t quantity, uint32_t quality) {
    if (quantity == 0) return;
    const auto facts = sink_.item_facts(item, quality);
    DestinyEvent event;
    event.kind = DestinyEvent::Kind::Gather;
    event.profession = profession;
    event.id = item;
    event.amount = static_cast<int32_t>(quantity);
    event.tags = facts.tags;
    event.rarity = facts.rarity;
    on_event(client_key, event);
}

void DestinyService::settle(const std::string& client_key) {
    if (!sink_.in_world(client_key)) return;
    auto* entry = entry_of(client_key);
    if (!entry) return;
    if (!entry->synced) {
        entry->synced = true;
        for (size_t t = 0; t < entry->progress.tracks.size(); ++t) {
            const auto& state = entry->progress.tracks[t];
            if (!state.blacklisted) {
                show_track(client_key, *entry, t);   // the milestones waiting for their Claim are among its quests
                continue;
            }
            std::vector<size_t> waiting;
            for (size_t m = 0; m < state.milestone_at.size(); ++m)
                if (DestinyQuestWire::unclaimed(state, m)) waiting.push_back(m);
            tell_blacklisted(client_key, *entry, t, {}, waiting);
        }
    }
    if (const double now = sink_.now_seconds(); now >= entry->standing_at) {
        entry->standing_at = now + 3;
        for (const auto& event : sink_.standing(client_key)) apply(client_key, *entry, event);
    }
    pay_due(client_key, *entry);   // what was owed from before: tasks done and milestones reached while nothing paid, a payment that was refused
    if ((!entry->dirty_tracks.empty() || !entry->dirty_tasks.empty()) && sink_.now_seconds() >= entry->flush_at) flush(client_key, *entry);
}

void DestinyService::forget(const std::string& client_key) {
    retry_at_.erase(client_key);
    const auto it = entries_.find(client_key);
    if (it == entries_.end()) return;
    flush(client_key, it->second);
    entries_.erase(it);
}

bool DestinyService::on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    switch (field) {
    case DestinyCodec::kServerGetDestinyClientData: {
        const auto request = DestinyCodec::read_client_data_request(data, end, pos);
        auto* entry = request ? entry_of(client_key) : nullptr;
        if (!entry) return false;
        // The window opening is a moment to count what is already true (a missed event does not stay missed).
        for (const auto& event : sink_.standing(client_key)) apply(client_key, *entry, event);
        const auto answer = client_data(entry->progress, *request);
        const bool sent = sink_.send_controller_rpc(client_key, DestinyCodec::kClientReceiveDestinyClientData, DestinyCodec::client_data(answer));
        spdlog::info("[Destinies] {} asks for {} tracks: {} answered (221 {})", client_key, request->size(), answer.size(), sent ? "sent" : "NOT sent");
        return true;
    }
    case DestinyCodec::kServerGetDestinyTrackMilestoneRewards: {
        const auto request = DestinyCodec::read_milestone_request(data, end, pos);
        const auto* track = request ? catalog().by_root(request->quest.guid) : nullptr;
        if (!track) return false;
        const auto* entry = entry_of(client_key);
        const auto answer = milestone_rewards(*track, entry ? &entry->progress.tracks[static_cast<size_t>(track - catalog().tracks().data())] : nullptr);
        const bool sent = sink_.send_controller_rpc(client_key, DestinyCodec::kClientReceiveDestinyTrackMilestoneRewards,
                                                    DestinyCodec::milestone_rewards(answer));
        spdlog::info("[Destinies] {} opens {}: {} milestone previews (222 {})", client_key, track->name, answer.previews.size(),
                     sent ? "sent" : "NOT sent");
        return true;
    }
    case DestinyCodec::kServerSetQuestBlacklisted: {
        const auto request = DestinyCodec::read_set_blacklisted(data, end, pos);
        if (!request) return false;
        auto* entry = entry_of(client_key);
        if (!entry) return false;
        // The window sends this for the tracks it selects and leaves; any other quest instance is none of ours.
        size_t track = entry->progress.tracks.size();
        for (size_t t = 0; t < entry->progress.tracks.size(); ++t)
            if (entry->progress.tracks[t].instance == request->instance) track = t;
        if (track == entry->progress.tracks.size()) return true;
        auto& state = entry->progress.tracks[track];
        spdlog::info("[Destinies] {} {} {}", client_key, request->blacklisted ? "blacklists" : "un-blacklists", catalog().tracks()[track].name);
        if (state.blacklisted != request->blacklisted) {
            state.blacklisted = request->blacklisted;
            entry->dirty_tracks.insert(track);
            flush(client_key, *entry);
        }
        if (request->blacklisted) hide_track(client_key, *entry, track);
        else if (sink_.in_world(client_key) && !sink_.holds_quest(client_key, state.instance)) show_track(client_key, *entry, track);
        return true;
    }
    default:
        return false;
    }
}

}  // namespace aoc::destinies
