#include "features/dynamic_events/runtime/event_spawn_book.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <string>

#include <fmt/format.h>

namespace aoc::dynamic_events {

EventSpawnBook::EventSpawnBook(uint64_t seed, double corpse_s) : random_(seed), corpse_s_(corpse_s) {}

void EventSpawnBook::open(uint64_t run, std::shared_ptr<const WorldEventSets> sets) {
    if (closed(run)) return;
    runs_[run].sets = std::move(sets);
}

double EventSpawnBook::draw_respawn(const EventRespawn& respawn) {
    if (respawn.variance_s <= 0) return std::max(0.0, respawn.s);
    std::uniform_real_distribution<double> spread(respawn.s - respawn.variance_s, respawn.s + respawn.variance_s);
    return std::max(0.0, spread(random_));
}

const EventSetEntry* EventSpawnBook::entry_of(const Slot& slot) const {
    const auto it = runs_.find(slot.run);
    if (it == runs_.end() || !it->second.sets) return nullptr;
    const auto* set = it->second.sets->set(slot.set);
    return set ? set->entry(slot.key) : nullptr;
}

EventSpawnBook::Slot* EventSpawnBook::slot_of_actor(const std::string& actor_id) {
    const auto it = actors_.find(actor_id);
    if (it == actors_.end()) return nullptr;
    const auto slot = slots_.find(it->second);
    return slot == slots_.end() ? nullptr : &slot->second;
}

size_t EventSpawnBook::activate(uint64_t run, const EventSetPlacement& placement, uint64_t owner_quest,
                                uint64_t owner_objective, double now, const Vec3& shift, std::string* why,
                                size_t* filtered, std::optional<Vec3> place_origin_cm) {
    const auto say = [why](std::string text) {
        if (why) *why = std::move(text);
    };
    if (filtered) *filtered = 0;
    if (closed(run)) {
        say(fmt::format("run {} is closed: no stand is accepted", run));
        return 0;
    }
    const auto it = runs_.find(run);
    if (it == runs_.end() || !it->second.sets) {
        say(fmt::format("run {} has no sets open", run));
        return 0;
    }
    auto& r = it->second;
    const auto* set = r.sets->set(placement.set);
    if (!set) {
        say(fmt::format("set {} is not in the event's sets", id_text(placement.set)));
        return 0;
    }
    if (placement.entries.empty()) {
        say(fmt::format("set {} {} has no placed point here (anchor {}{}{})", id_text(placement.set), set->name,
                        placement.anchor_kind, placement.note.empty() ? "" : ": ", placement.note));
        return 0;
    }
    // Harbinger H0b: a set whose filter does not admit this placement's place stands nothing here.
    if (!r.sets->admits(set->filter, placement.location)) {
        const auto* f = r.sets->filter(set->filter);
        say(fmt::format("its filter {} does not admit this place {}", f ? f->text() : id_text(set->filter),
                        id_text(placement.location)));
        if (filtered) *filtered = placement.entries.size();
        return 0;
    }
    r.running_owners.insert({owner_quest, owner_objective});
    const auto identity = fmt::format("{}:{}:{}:{}:{}", placement.quest, placement.objective, placement.list,
                                      placement.action, placement.spawn);
    if (const auto known = r.activations.find(identity); known != r.activations.end()) {
        // Activated again: every slot with no creature standing and none on the way stands again now -- a dead one, and
        // one taken down with its owner, its set or its stage (a respawn that was waiting when its stage ended: review
        // F3). Not one a GM despawned or the server could not stand: those never stand again.
        size_t queued = 0;
        for (auto& [id, slot] : slots_)
            if (slot.run == run && slot.activation == known->second && !slot.removed &&
                (slot.state == Slot::State::Dead || slot.state == Slot::State::Down)) {
                slot.state = Slot::State::Pending;
                slot.due = now;
                slot.owner_quest = owner_quest;
                slot.owner_objective = owner_objective;
                ++queued;
            }
        return queued;
    }
    const auto activation = next_activation_++;
    r.activations.emplace(identity, activation);
    uint32_t number = 0;
    for (const auto& [id, slot] : slots_)
        if (slot.run == run) number = std::max(number, slot.number);
    size_t queued = 0, left_out = 0;
    std::set<std::string> left_out_by;
    for (const auto& placed : placement.entries) {
        const auto* entry = set->entry(placed.key);
        if (!entry) {
            say(fmt::format("set {} has no entry {}", set->name, placed.key));
            continue;
        }
        // Harbinger H0b: an entry whose own filter does not admit this place gets no slot.
        if (!r.sets->admits(entry->filter, placement.location)) {
            ++left_out;
            const auto* f = r.sets->filter(entry->filter);
            left_out_by.insert(f ? f->name : id_text(entry->filter));
            continue;
        }
        Slot slot;
        slot.run = run;
        slot.number = ++number;
        slot.activation = activation;
        slot.set = placement.set;
        slot.key = placed.key;
        slot.at_cm = {placed.at_cm.x + shift.x, placed.at_cm.y + shift.y, placed.at_cm.z + shift.z};
        slot.on_landscape = placement.anchor_kind == "place_origin";
        if (slot.on_landscape && place_origin_cm)
            slot.place_origin_cm = Vec3{place_origin_cm->x + shift.x, place_origin_cm->y + shift.y,
                                        place_origin_cm->z + shift.z};
        slot.yaw_deg = placed.yaw_deg;
        slot.owner_quest = owner_quest;
        slot.owner_objective = owner_objective;
        slot.due = now;
        slots_.emplace((static_cast<uint64_t>(run) << 20) | slot.number, slot);
        ++queued;
    }
    if (left_out) {
        std::string names;
        for (const auto& n : left_out_by) names += (names.empty() ? "" : ", ") + n;
        say(fmt::format("{} of its {} entries left out here by their filter ({})", left_out, placement.entries.size(),
                        names));
        if (filtered) *filtered = left_out;
    }
    return queued;
}

std::vector<std::string> EventSpawnBook::retire_where(uint64_t run, const std::function<bool(const Slot&)>& which) {
    std::vector<std::string> out;
    std::set<std::string> summoners;  // the live actors taken down: what they summoned goes with them (H5b2)
    const auto take_down = [&](Slot& slot) {
        if (slot.state == Slot::State::Alive) {
            out.push_back(slot.actor);
            summoners.insert(slot.actor);
            actors_.erase(slot.actor);
            slot.state = Slot::State::Down;
        } else if (slot.state == Slot::State::Pending) {
            slot.state = Slot::State::Down;
        } else if (slot.state == Slot::State::Dead) {
            slot.state = Slot::State::Down;  // its corpse keeps its clock
        }
        if (slot.summon) slot.removed = true;  // a summoned slot never stands again
    };
    for (auto& [id, slot] : slots_)
        if (slot.run == run && which(slot)) take_down(slot);
    if (!summoners.empty())
        for (auto& [id, slot] : slots_)
            if (slot.run == run && slot.summon && summoners.count(slot.summoner) &&
                (slot.state == Slot::State::Alive || slot.state == Slot::State::Pending))
                take_down(slot);
    return out;
}

size_t EventSpawnBook::summon(const std::string& summoner, const EventSummon& what, const std::vector<EventSpot>& spots,
                              double now, std::string* why) {
    const auto say = [why](std::string text) {
        if (why) *why = std::move(text);
    };
    const auto* from = slot_of_actor(summoner);
    if (!from || from->actor != summoner || from->state != Slot::State::Alive) {
        say(summoner + " is not a live creature of a run");
        return 0;
    }
    if (closed(from->run)) {
        say(fmt::format("run {} is closed: no stand is accepted", from->run));
        return 0;
    }
    if (spots.empty()) {
        say("no spot to stand at");
        return 0;
    }
    const Slot summoner_slot = *from;  // the map grows below
    uint32_t number = 0;
    for (const auto& [id, slot] : slots_)
        if (slot.run == summoner_slot.run) number = std::max(number, slot.number);
    const auto* entry = entry_of(summoner_slot);
    for (const auto& spot : spots) {
        Slot slot;
        slot.run = summoner_slot.run;
        slot.number = ++number;
        slot.at_cm = spot.at_cm;
        slot.yaw_deg = spot.yaw_deg;
        slot.owner_quest = summoner_slot.owner_quest;
        slot.owner_objective = summoner_slot.owner_objective;
        slot.due = now;
        slot.summoner = summoner;
        slot.summon = what;
        if (entry) {
            slot.alignments = entry->alignments;
            slot.alignments_without_guids = entry->alignments_without_guids;
        }
        slots_.emplace((static_cast<uint64_t>(slot.run) << 20) | slot.number, slot);
    }
    return spots.size();
}

size_t EventSpawnBook::summoned(const std::string& summoner) const {
    size_t n = 0;
    for (const auto& [id, slot] : slots_)
        n += slot.summon && slot.summoner == summoner &&
             (slot.state == Slot::State::Alive || slot.state == Slot::State::Pending);
    return n;
}

std::vector<std::string> EventSpawnBook::retire_summoned(const std::string& summoner) {
    std::vector<std::string> out;
    std::set<uint64_t> runs;
    for (const auto& [id, slot] : slots_)
        if (slot.summon && slot.summoner == summoner) runs.insert(slot.run);
    for (const auto run : runs) {
        auto gone = retire_where(run, [&summoner](const Slot& slot) {
            return slot.summon && slot.summoner == summoner;
        });
        out.insert(out.end(), gone.begin(), gone.end());
    }
    return out;
}

std::vector<std::string> EventSpawnBook::deactivate(uint64_t run, uint64_t set) {
    return retire_where(run, [set](const Slot& slot) { return slot.set == set; });
}

void EventSpawnBook::owner_ended(uint64_t run, uint64_t quest, uint64_t objective) {
    const auto it = runs_.find(run);
    if (it == runs_.end()) return;
    it->second.running_owners.erase({quest, objective});
    for (auto& [id, slot] : slots_)
        if (slot.run == run && slot.owner_quest == quest && slot.owner_objective == objective &&
            slot.state == Slot::State::Pending)
            slot.state = Slot::State::Down;
}

std::vector<std::string> EventSpawnBook::retire_owner(uint64_t run, uint64_t quest, uint64_t objective) {
    return retire_where(run, [quest, objective](const Slot& slot) {
        return slot.owner_quest == quest && slot.owner_objective == objective;
    });
}

std::vector<std::string> EventSpawnBook::retire_owner_sets(uint64_t run, uint64_t quest, uint64_t objective,
                                                           const std::set<uint64_t>& sets) {
    return retire_where(run, [quest, objective, &sets](const Slot& slot) {
        return slot.owner_quest == quest && slot.owner_objective == objective && sets.count(slot.set) != 0;
    });
}

std::vector<std::string> EventSpawnBook::quest_exited(uint64_t run, uint64_t quest) {
    return retire_where(run, [quest](const Slot& slot) { return slot.owner_quest == quest; });
}

EventSpawnBook::TickOut EventSpawnBook::tick(double now, size_t budget) {
    TickOut out;
    for (auto it = corpses_.begin(); it != corpses_.end();) {
        if (it->second.retire_at <= now) {
            out.retire.push_back(it->first);
            actors_.erase(it->first);
            it = corpses_.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<Slot*> due;
    for (auto& [id, slot] : slots_)
        if (slot.state == Slot::State::Pending && slot.due <= now && !closed(slot.run)) due.push_back(&slot);
    std::stable_sort(due.begin(), due.end(), [](const Slot* a, const Slot* b) {
        if (a->due != b->due) return a->due < b->due;
        if (a->run != b->run) return a->run < b->run;
        return a->number < b->number;
    });
    if (!due.empty()) {
        if (const auto refused = refusal()) {
            for (const auto* slot : due) {
                auto& r = runs_[slot->run];
                if (!r.refusal_said) {
                    r.refusal_said = true;
                    out.said.push_back(fmt::format("run {}: stands refused: {}", slot->run, *refused));
                }
            }
            due.clear();
        }
    }
    for (auto* slot : due) {
        if (out.stands.size() >= budget) break;
        if (slot->summon) {
            // Harbinger H5b2: a summoned slot stands its own class, at the summoner's level, on its side.
            const auto& what = *slot->summon;
            EventStand stand;
            slot->stands += 1;
            stand.actor_id = fmt::format("{}{}-{}#{}", kEventActorPrefix, slot->run, slot->number, slot->stands);
            stand.run = slot->run;
            stand.slot = slot->number;
            stand.stand = slot->stands;
            stand.definition_guid = what.definition_guid;
            stand.class_name = what.class_name;
            stand.class_path = what.class_path;
            stand.display_name = what.display_name;
            stand.blueprint = what.blueprint;
            stand.level = stand.level_min = stand.level_max = what.level;
            stand.at_cm = slot->at_cm;
            stand.yaw_deg = slot->yaw_deg;
            stand.alignments = slot->alignments;
            stand.alignments_without_guids = slot->alignments_without_guids;
            slot->chosen = what.display_name.empty() ? what.class_name : what.display_name;
            slot->state = Slot::State::Alive;
            slot->actor = stand.actor_id;
            actors_[stand.actor_id] = (static_cast<uint64_t>(slot->run) << 20) | slot->number;
            out.stands.push_back(std::move(stand));
            continue;
        }
        const auto* entry = entry_of(*slot);
        if (!entry || entry->classes.empty()) {
            slot->state = Slot::State::Down;
            slot->removed = true;
            out.said.push_back(fmt::format("run {} slot {}: entry {} of set {} has no class to stand", slot->run,
                                           slot->number, slot->key, id_text(slot->set)));
            continue;
        }
        uint64_t total = 0;
        for (const auto& c : entry->classes) total += std::max<uint32_t>(1, c.weight);
        std::uniform_int_distribution<uint64_t> pick(0, total - 1);
        auto roll = pick(random_);
        const EventSetClass* choice = &entry->classes.front();
        for (const auto& c : entry->classes) {
            const uint64_t w = std::max<uint32_t>(1, c.weight);
            if (roll < w) {
                choice = &c;
                break;
            }
            roll -= w;
        }
        std::uniform_int_distribution<int32_t> level(entry->level_min, entry->level_max);
        EventStand stand;
        slot->stands += 1;
        stand.actor_id = fmt::format("{}{}-{}#{}", kEventActorPrefix, slot->run, slot->number, slot->stands);
        stand.run = slot->run;
        stand.slot = slot->number;
        stand.stand = slot->stands;
        stand.set = slot->set;
        stand.entry_key = slot->key;
        stand.spawn_record = entry->instance;
        stand.definition_guid = choice->asset;
        stand.class_name = choice->class_name;
        stand.class_path = choice->class_path;
        stand.display_name = choice->display_name;
        stand.snapping = entry->snapping;
        stand.blueprint = choice->blueprint;
        stand.level = level(random_);
        stand.level_min = entry->level_min;
        stand.level_max = entry->level_max;
        stand.at_cm = slot->at_cm;
        stand.on_landscape = slot->on_landscape;
        stand.place_origin_cm = slot->place_origin_cm;
        stand.yaw_deg = slot->yaw_deg;
        stand.alignments = entry->alignments;
        stand.alignments_without_guids = entry->alignments_without_guids;
        stand.aggro_radius_cm = entry->aggro_radius_cm;
        stand.rare_spawn = choice->rare;
        stand.tags = choice->tags;
        if (const auto* interact = entry->object_interact()) {
            stand.object = true;
            stand.interact = *interact;
            stand.map_registration = entry->map_registration;
            stand.blood_hoard = entry->blood_hoard();
        }
        slot->rare = choice->rare;
        slot->chosen = choice->display_name.empty() ? choice->class_name : choice->display_name;
        slot->state = Slot::State::Alive;
        slot->actor = stand.actor_id;
        actors_[stand.actor_id] = (static_cast<uint64_t>(slot->run) << 20) | slot->number;
        out.stands.push_back(std::move(stand));
    }
    // A closed run whose corpses are all gone is forgotten.
    for (auto it = runs_.begin(); it != runs_.end();) {
        const auto run = it->first;
        if (closed(run) && !corpses(run)) {
            for (auto s = slots_.begin(); s != slots_.end();) s = s->second.run == run ? slots_.erase(s) : std::next(s);
            it = runs_.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

void EventSpawnBook::stand_failed(const std::string& actor_id) {
    if (auto* slot = slot_of_actor(actor_id); slot && slot->actor == actor_id) {
        slot->state = Slot::State::Down;
        slot->removed = true;
        slot->refused = true;
    }
    actors_.erase(actor_id);
}

std::optional<EventActor> EventSpawnBook::actor(const std::string& actor_id) const {
    const auto it = actors_.find(actor_id);
    if (it == actors_.end()) return std::nullopt;
    const auto s = slots_.find(it->second);
    if (s == slots_.end()) return std::nullopt;
    const auto& slot = s->second;
    EventActor out;
    out.actor_id = actor_id;
    out.run = slot.run;
    out.slot = slot.number;
    out.set = slot.set;
    out.entry_key = slot.key;
    out.owner_quest = slot.owner_quest;
    out.owner_objective = slot.owner_objective;
    out.at_cm = slot.at_cm;
    out.summoner = slot.summoner;
    if (const auto* entry = slot.summon ? nullptr : entry_of(slot)) {
        out.spawn_record = entry->instance;
        out.tags = entry->tags;
        if (const auto* interact = entry->object_interact()) {
            out.object = true;
            out.chest = entry->chest();
            out.blood_hoard = entry->blood_hoard();
            out.interact = *interact;
        }
    }
    return out;
}

bool EventSpawnBook::stands_again(const std::string& actor_id) const {
    if (actor_id.rfind(kEventActorPrefix, 0) != 0) return false;
    const char* p = actor_id.data() + kEventActorPrefix.size();
    const char* end = actor_id.data() + actor_id.size();
    uint64_t run = 0;
    uint32_t number = 0;
    auto parsed = std::from_chars(p, end, run);
    if (parsed.ec != std::errc() || parsed.ptr == end || *parsed.ptr != '-') return false;
    parsed = std::from_chars(parsed.ptr + 1, end, number);
    if (parsed.ec != std::errc() || (parsed.ptr != end && *parsed.ptr != '#')) return false;
    const auto it = slots_.find((run << 20) | number);
    if (it == slots_.end() || closed(run)) return false;
    const auto& slot = it->second;
    switch (slot.state) {
    case Slot::State::Alive:
    case Slot::State::Pending: return true;
    case Slot::State::Dead: {  // a Refill death is Pending at once (schedule_respawn); AllDead waits for the rest
        const auto r = runs_.find(slot.run);
        if (r == runs_.end() || !r->second.running_owners.count({slot.owner_quest, slot.owner_objective}))
            return false;
        const auto* entry = entry_of(slot);
        return entry && entry->respawn.rule == EventRespawn::Rule::AllDead && entry->respawn.respawns();
    }
    case Slot::State::Down: return false;
    }
    return false;
}

std::optional<EventActor> EventSpawnBook::died(const std::string& actor_id, double now) {
    auto* slot = slot_of_actor(actor_id);
    if (!slot || slot->actor != actor_id || slot->state != Slot::State::Alive) return std::nullopt;
    slot->state = Slot::State::Dead;
    corpses_[actor_id] = {slot->run, now + corpse_s_};
    return actor(actor_id);
}

bool EventSpawnBook::schedule_respawn(const std::string& actor_id, double now) {
    auto* slot = slot_of_actor(actor_id);
    if (!slot || slot->actor != actor_id || slot->state != Slot::State::Dead || closed(slot->run)) return false;
    const auto r = runs_.find(slot->run);
    if (r == runs_.end() || !r->second.running_owners.count({slot->owner_quest, slot->owner_objective})) return false;
    const auto* entry = entry_of(*slot);
    if (!entry || !entry->respawn.respawns() || entry->object()) return false;
    // Never stand a replacement before the dead actor's corpse retires (#1798: legacy sets authored with 0.1-1.0 s
    // Refill/AllDead timers would otherwise instant-respawn right on top of their 15 s corpses).
    const auto delay = [&] { return std::max(draw_respawn(entry->respawn), std::max(0.0, corpse_s_)); };
    if (entry->respawn.rule == EventRespawn::Rule::Refill) {
        slot->state = Slot::State::Pending;
        slot->due = now + delay();
        return true;
    }
    // AllDead: once every slot of the activation is down, they stand again together.
    for (const auto& [id, other] : slots_)
        if (other.run == slot->run && other.activation == slot->activation &&
            (other.state == Slot::State::Alive || other.state == Slot::State::Pending))
            return false;
    const double due = now + delay();
    for (auto& [id, other] : slots_)
        if (other.run == slot->run && other.activation == slot->activation && other.state == Slot::State::Dead) {
            other.state = Slot::State::Pending;
            other.due = due;
        }
    return true;
}

size_t EventSpawnBook::available_for(uint64_t run,
                                     const std::function<bool(uint64_t set, uint32_t entry_key)>& matches) const {
    size_t n = 0;
    for (const auto& [id, slot] : slots_) {
        if (slot.run != run) continue;
        if (slot.state != Slot::State::Alive && slot.state != Slot::State::Pending) continue;
        if (matches(slot.set, slot.key)) ++n;
    }
    return n;
}

bool EventSpawnBook::schedule_uncredited_refill(const std::string& actor_id, double due) {
    auto* slot = slot_of_actor(actor_id);
    if (!slot || slot->actor != actor_id || slot->state != Slot::State::Dead || closed(slot->run)) return false;
    const auto r = runs_.find(slot->run);
    if (r == runs_.end() || !r->second.running_owners.count({slot->owner_quest, slot->owner_objective})) return false;
    const auto* entry = entry_of(*slot);
    if (!entry || entry->object()) return false;
    slot->state = Slot::State::Pending;
    slot->due = due;
    return true;
}

std::vector<std::string> EventSpawnBook::close(uint64_t run) {
    auto out = retire_where(run, [](const Slot&) { return true; });
    closed_.insert(run);
    if (const auto it = runs_.find(run); it != runs_.end()) it->second.running_owners.clear();
    return out;
}

bool EventSpawnBook::retire_one(const std::string& actor_id) {
    auto* slot = slot_of_actor(actor_id);
    if (!slot || slot->actor != actor_id || slot->state != Slot::State::Alive) return false;
    slot->state = Slot::State::Down;
    slot->removed = true;
    actors_.erase(actor_id);
    return true;
}

std::vector<std::string> EventSpawnBook::retire_all(uint64_t run) {
    std::vector<std::string> out;
    for (auto& [id, slot] : slots_)
        if (slot.run == run && slot.state == Slot::State::Alive) {
            out.push_back(slot.actor);
            actors_.erase(slot.actor);
            slot.state = Slot::State::Down;
            slot.removed = true;
        } else if (slot.run == run && slot.summon && slot.state == Slot::State::Pending) {
            // Harbinger H5b2: its summoner went with the rest.
            slot.state = Slot::State::Down;
            slot.removed = true;
        }
    return out;
}

void EventSpawnBook::fast_forward(uint64_t run, double seconds) {
    if (seconds <= 0) return;
    for (auto& [id, slot] : slots_)
        if (slot.run == run && slot.state == Slot::State::Pending) slot.due -= seconds;
    for (auto& [id, corpse] : corpses_)
        if (corpse.run == run) corpse.retire_at -= seconds;
}

size_t EventSpawnBook::alive(uint64_t run) const {
    size_t n = 0;
    for (const auto& [id, slot] : slots_)
        if (slot.run == run && slot.state == Slot::State::Alive) ++n;
    return n;
}

size_t EventSpawnBook::pending(uint64_t run) const {
    size_t n = 0;
    for (const auto& [id, slot] : slots_)
        if (slot.run == run && slot.state == Slot::State::Pending) ++n;
    return n;
}

size_t EventSpawnBook::corpses(uint64_t run) const {
    size_t n = 0;
    for (const auto& [id, corpse] : corpses_)
        if (corpse.run == run) ++n;
    return n;
}

std::vector<std::string> EventSpawnBook::live_actors(uint64_t run) const {
    std::vector<std::string> out;
    for (const auto& [id, slot] : slots_)
        if (slot.run == run && slot.state == Slot::State::Alive) out.push_back(slot.actor);
    return out;
}

size_t EventSpawnBook::owned(uint64_t run, uint64_t quest, uint64_t objective) const {
    size_t n = 0;
    for (const auto& [id, slot] : slots_)
        n += slot.run == run && slot.owner_quest == quest && slot.owner_objective == objective &&
             slot.state != Slot::State::Down && !slot.summon;
    return n;
}

std::set<uint64_t> EventSpawnBook::owned_sets(uint64_t run, uint64_t quest, uint64_t objective) const {
    std::set<uint64_t> out;
    for (const auto& [id, slot] : slots_)
        if (slot.run == run && slot.owner_quest == quest && slot.owner_objective == objective &&
            slot.state != Slot::State::Down && !slot.summon)
            out.insert(slot.set);
    return out;
}

EventSpawnBook::Census EventSpawnBook::census(uint64_t run, const std::vector<uint64_t>& sets,
                                              uint64_t owner_quest) const {
    Census out;
    for (const auto& [id, slot] : slots_) {
        if (slot.run != run || std::find(sets.begin(), sets.end(), slot.set) == sets.end()) continue;
        if (owner_quest && slot.owner_quest != owner_quest) continue;
        ++out.slots;
        const uint32_t took = slot.stands - (slot.refused ? 1 : 0);
        switch (slot.state) {
        case Slot::State::Alive:
            ++out.stood;
            ++out.alive;
            out.actors.push_back(slot.actor);
            if (slot.rare) out.rares.push_back(slot.chosen);
            break;
        case Slot::State::Pending:
            if (took == 0) ++out.waiting;
            else {
                ++out.stood;
                ++out.gone;
                ++out.again;
            }
            break;
        case Slot::State::Dead:
        case Slot::State::Down:
            if (took > 0) {
                ++out.stood;
                ++out.gone;
                if (slot.removed) ++out.removed;
                if (slot.removed && slot.refused) ++out.refused;
            }
            break;
        }
    }
    return out;
}

std::vector<EventSpawnBook::Target> EventSpawnBook::targets(uint64_t run) const {
    std::vector<Target> out;
    if (closed(run)) return out;
    for (const auto& [id, slot] : slots_) {
        if (slot.run != run || slot.removed || slot.summon) continue;
        if (slot.state == Slot::State::Alive)
            out.push_back({slot.actor, slot.set, slot.key, slot.at_cm, slot.owner_quest, slot.owner_objective});
        else if (slot.state == Slot::State::Pending && slot.stands == 0)
            out.push_back({{}, slot.set, slot.key, slot.at_cm, slot.owner_quest, slot.owner_objective});
    }
    return out;
}

// ---- Harbinger H0: a restart mid-run -----------------------------------------------------------------------------------

nlohmann::json EventSpawnBook::save(uint64_t run, double offset) const {
    using Json = nlohmann::json;
    const auto it = runs_.find(run);
    if (it == runs_.end() || closed(run)) return nullptr;
    Json owners = Json::array();
    for (const auto& [quest, objective] : it->second.running_owners)
        owners.push_back(Json::array({id_text(quest), id_text(objective)}));
    Json activations = Json::object();
    for (const auto& [identity, activation] : it->second.activations) activations[identity] = activation;
    const auto state_name = [](Slot::State state) {
        switch (state) {
        case Slot::State::Pending: return "pending";
        case Slot::State::Alive: return "alive";
        case Slot::State::Dead: return "dead";
        case Slot::State::Down: return "down";
        }
        return "down";
    };
    Json slots = Json::array();
    for (const auto& [id, slot] : slots_) {
        // Harbinger H5b2: a summoned slot is not kept -- its summoner stands afresh after a restart.
        if (slot.run != run || slot.summon) continue;
        Json row{{"number", slot.number},
                 {"activation", slot.activation},
                 {"set", id_text(slot.set)},
                 {"key", slot.key},
                 {"at", Json::array({slot.at_cm.x, slot.at_cm.y, slot.at_cm.z})},
                 {"on_landscape", slot.on_landscape},
                 {"yaw", slot.yaw_deg},
                 {"owner", Json::array({id_text(slot.owner_quest), id_text(slot.owner_objective)})},
                 {"state", state_name(slot.state)},
                 {"stands", slot.stands},
                 {"removed", slot.removed},
                 {"refused", slot.refused}};
        if (slot.state == Slot::State::Pending) row["due"] = slot.due + offset;
        if (slot.place_origin_cm)  // #1076: a cave place's origin, the floor its slot stands from
            row["place_origin"] = Json::array({slot.place_origin_cm->x, slot.place_origin_cm->y, slot.place_origin_cm->z});
        slots.push_back(std::move(row));
    }
    return Json{{"owners", owners}, {"activations", activations}, {"slots", slots}};
}

size_t EventSpawnBook::restore(uint64_t run, const nlohmann::json& saved, double offset, double now, std::string* why) {
    const auto say = [why](std::string text) {
        if (why) *why = std::move(text);
    };
    const auto it = runs_.find(run);
    if (closed(run) || it == runs_.end() || !it->second.sets) {
        say(fmt::format("run {} is not open with its sets", run));
        return 0;
    }
    if (std::any_of(slots_.begin(), slots_.end(), [run](const auto& s) { return s.second.run == run; })) {
        say(fmt::format("run {} holds slots already", run));
        return 0;
    }
    if (!saved.is_object()) {
        say("no book was saved for it");
        return 0;
    }
    auto& r = it->second;
    for (const auto& owner : saved.at("owners"))
        r.running_owners.insert({record_id(owner.at(0)), record_id(owner.at(1))});
    // The activation ids are this book's own: each saved one gets a new id, the same for all its slots.
    std::map<uint64_t, uint64_t> renumbered;
    const auto renumber = [&](uint64_t old) {
        const auto [at, fresh] = renumbered.try_emplace(old, 0);
        if (fresh) at->second = next_activation_++;
        return at->second;
    };
    for (const auto& [identity, activation] : saved.at("activations").items())
        r.activations[identity] = renumber(activation.get<uint64_t>());
    size_t standing = 0;
    for (const auto& row : saved.at("slots")) {
        Slot slot;
        slot.run = run;
        slot.number = row.at("number").get<uint32_t>();
        slot.activation = renumber(row.at("activation").get<uint64_t>());
        slot.set = record_id(row.at("set"));
        slot.key = row.at("key").get<uint32_t>();
        const auto& at = row.at("at");
        slot.at_cm = {at.at(0).get<double>(), at.at(1).get<double>(), at.at(2).get<double>()};
        slot.on_landscape = row.value("on_landscape", false);
        if (const auto origin = row.find("place_origin"); origin != row.end() && origin->is_array())
            slot.place_origin_cm = Vec3{origin->at(0).get<double>(), origin->at(1).get<double>(), origin->at(2).get<double>()};
        slot.yaw_deg = row.value("yaw", 0.0);
        slot.owner_quest = record_id(row.at("owner").at(0));
        slot.owner_objective = record_id(row.at("owner").at(1));
        slot.stands = row.value("stands", uint32_t{0});
        slot.removed = row.value("removed", false);
        slot.refused = row.value("refused", false);
        const auto state = row.at("state").get<std::string>();
        if (state == "alive") {
            // Its creature went with the old process: it stands again at once.
            slot.state = Slot::State::Pending;
            slot.due = now;
        } else if (state == "pending") {
            slot.state = Slot::State::Pending;
            slot.due = row.contains("due") && row.at("due").is_number() ? row.at("due").get<double>() - offset : now;
        } else if (state == "dead") {
            slot.state = Slot::State::Dead;  // no respawn was queued for it; its corpse went with the old process
        } else if (state == "down") {
            slot.state = Slot::State::Down;
        } else {
            throw std::runtime_error("slot " + std::to_string(slot.number) + " has no state \"" + state + "\"");
        }
        standing += slot.state == Slot::State::Pending;
        slots_.emplace((static_cast<uint64_t>(run) << 20) | slot.number, slot);
    }
    return standing;
}

}  // namespace aoc::dynamic_events
