// ============================================================================
//  features/caravans/net/caravan_event.cpp -- see caravan_event.h and docs/caravans-event-offer.md.
// ============================================================================
#include "features/caravans/net/caravan_event.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::Alignment;
using aoc::protocol::emit::CaravanEventCodec;
using aoc::protocol::emit::CaravanQuest;
using aoc::protocol::emit::EventRowCopy;
using aoc::protocol::emit::QuestGuid;
using aoc::protocol::emit::QuestJoinRequest;
using aoc::protocol::emit::QuestParticipationGroups;

namespace {

/// The notation the notes write a guid in: four u32 words.
std::string guid_text(const QuestGuid& guid) { return fmt::format("{:08x}-{:08x}-{:08x}-{:08x}", guid[0], guid[1], guid[2], guid[3]); }

bool is_zero(const QuestGuid& guid) { return guid == QuestGuid{}; }

const char* side_text(EventSide side) { return side == EventSide::Attacker ? "an Attacker" : "a Defender"; }

}  // namespace

// ---- ParticipationGroupsReplication ----------------------------------------------------------------------------------

ParticipationGroupsReplication::Array ParticipationGroupsReplication::set(const QuestGuid& instance, const std::vector<std::string>& groups) const {
    Array out;
    if (key_ == 0) {
        out.base_key = 0;
        out.array_key = 1 + static_cast<uint32_t>(groups.size());   // the item added, then each group: A259 (two groups) is 3, pkt203 and pkt213 (one) are 2
    } else {
        out.base_key = static_cast<int32_t>(key_);
        out.array_key = key_ + 1;
    }
    const auto held = ids_.find(instance);
    out.changed.emplace_back(held != ids_.end() ? held->second : next_id_, QuestParticipationGroups{instance, groups});
    return out;
}

std::optional<ParticipationGroupsReplication::Array> ParticipationGroupsReplication::remove(const QuestGuid& instance) const {
    const auto held = ids_.find(instance);
    if (held == ids_.end()) return std::nullopt;
    Array out;
    out.base_key = static_cast<int32_t>(key_);
    out.array_key = key_ + 1;
    out.deleted = {held->second};
    return out;
}

void ParticipationGroupsReplication::sent(const Array& array) {
    key_ = array.array_key;
    for (const auto id : array.deleted) {
        for (auto it = ids_.begin(); it != ids_.end();) {
            if (it->second == id) it = ids_.erase(it);
            else ++it;
        }
    }
    for (const auto& [id, item] : array.changed) {
        ids_[item.quest_instance] = id;
        if (id >= next_id_) next_id_ = id + 1;
    }
}

// ---- CaravanEvent -----------------------------------------------------------------------------------------------------

Alignment CaravanEvent::alignment_of(EventSide side, const QuestGuid& instance) {
    return Alignment{side == EventSide::Attacker ? kEventAttackerAlignment : kEventDefenderAlignment, {instance}};
}

std::vector<std::string> CaravanEvent::groups_for(EventSide side, bool owner) {
    if (owner) return {CaravanEventCodec::kOwnerGroup, CaravanEventCodec::kActorAuthGroup};
    return {side == EventSide::Attacker ? CaravanEventCodec::kAttackerGroup : CaravanEventCodec::kDefenderGroup};
}

const char* CaravanEvent::text(JoinOutcome outcome) {
    switch (outcome) {
        case JoinOutcome::Joined: return "joined";
        case JoinOutcome::UnknownInstance: return "no event has that quest instance";
        case JoinOutcome::WrongSource: return "the source actor is not that event's";
        case JoinOutcome::NotAGroup: return "the request does not ask for exactly one of caravan_Attacker and caravan_Defender";
        case JoinOutcome::OwnerAsAttacker: return "the wagon's owner is never an Attacker (IsVehicleOwner)";
        case JoinOutcome::AlreadyIn: return "the player is in the event already";
    }
    return "?";
}

const char* CaravanEvent::text(LeaveOutcome outcome) {
    switch (outcome) {
        case LeaveOutcome::Left: return "left";
        case LeaveOutcome::UnknownInstance: return "no event has that quest instance";
        case LeaveOutcome::NotIn: return "the player is not in that event";
        case LeaveOutcome::Owner: return "the wagon's owner cannot leave (caravan_ActorAuth is a PermanentParticipant)";
    }
    return "?";
}

CaravanEvent::Info* CaravanEvent::find_wagon(const std::string& wagon) {
    const auto it = std::find_if(events_.begin(), events_.end(), [&](const Info& event) { return event.wagon == wagon; });
    return it == events_.end() ? nullptr : &*it;
}

CaravanEvent::Info* CaravanEvent::find_instance(const QuestGuid& instance) {
    const auto it = std::find_if(events_.begin(), events_.end(), [&](const Info& event) { return event.instance == instance; });
    return it == events_.end() ? nullptr : &*it;
}

const CaravanEvent::Info* CaravanEvent::find_wagon(const std::string& wagon) const {
    const auto it = std::find_if(events_.begin(), events_.end(), [&](const Info& event) { return event.wagon == wagon; });
    return it == events_.end() ? nullptr : &*it;
}

const CaravanEvent::Info* CaravanEvent::find_instance(const QuestGuid& instance) const {
    const auto it = std::find_if(events_.begin(), events_.end(), [&](const Info& event) { return event.instance == instance; });
    return it == events_.end() ? nullptr : &*it;
}

std::optional<CaravanEvent::Info> CaravanEvent::of_wagon(const std::string& wagon) const {
    const Info* event = find_wagon(wagon);
    if (!event) return std::nullopt;
    return *event;
}

std::optional<EventSide> CaravanEvent::side_of(const QuestGuid& instance, const std::string& client_key) const {
    const Info* event = find_instance(instance);
    if (!event) return std::nullopt;
    for (const auto& member : event->members)
        if (member.client_key == client_key) return member.side;
    return std::nullopt;
}

std::optional<QuestGuid> CaravanEvent::fresh_guid(const QuestGuid* other) {
    for (int attempt = 0; attempt < kGuidAttempts; ++attempt) {
        const QuestGuid guid = sink_.random_guid();
        if (is_zero(guid)) continue;
        if (other && *other == guid) continue;
        const bool taken = std::any_of(events_.begin(), events_.end(), [&](const Info& event) { return event.instance == guid || event.source_actor == guid; });
        if (!taken) return guid;
    }
    return std::nullopt;
}

std::optional<EventRow> CaravanEvent::row_of(const Info& event, const Member& member) {
    if (!event.quest) return std::nullopt;
    // The launcher's copy is the owner's (A__SPAWN_caravan_start pkt259), an Attacker's the Attacker's (L__Attacker pkt223); no capture gives a non-owner Defender a row.
    if (!event.owner.empty() && member.client_key == event.owner) return EventRow{&*event.quest, EventRowCopy::Launcher};
    if (member.side == EventSide::Attacker) return EventRow{&*event.quest, EventRowCopy::Attacker};
    return std::nullopt;
}

bool CaravanEvent::tell_groups(const std::string& client_key, const QuestGuid& instance, const std::vector<std::string>* groups, const EventRow* row) {
    ParticipationGroupsReplication* keys = sink_.groups_of(client_key);
    if (!keys) return false;
    std::optional<ParticipationGroupsReplication::Array> array;
    if (groups) array = keys->set(instance, *groups);
    else array = keys->remove(instance);
    if (!array) return false;
    if (!sink_.send_participation_groups(client_key, *array, row)) {
        spdlog::warn("[CaravanEvent] field 8 of {}'s quest consumer ({} the item of {}{}) could not be sent", client_key, groups ? "giving" : "deleting", guid_text(instance), row ? ", with the row" : "");
        return false;
    }
    keys->sent(*array);
    return true;
}

std::optional<CaravanEvent::Started> CaravanEvent::start(const std::string& wagon, const std::string& owner_key, const QuestGuid& source_actor, const CaravanQuest* quest) {
    if (wagon.empty() || owner_key.empty() || is_zero(source_actor)) return std::nullopt;
    if (const Info* running = find_wagon(wagon)) return Started{running->instance, running->source_actor, false};

    // The instance is the sink's random guid, and not the source actor (the 950 echoes the pair: two equal halves would say nothing).
    const auto instance = fresh_guid(&source_actor);
    if (!instance) {
        spdlog::warn("[CaravanEvent] the wagon {}'s event is not started: the sink gave no usable guid in {} asks", wagon, kGuidAttempts);
        return std::nullopt;
    }

    Info event;
    event.wagon = wagon;
    event.owner = owner_key;
    event.instance = *instance;
    event.source_actor = source_actor;
    if (quest) {
        // The caller's quest holds the objectives, the start time and the reward; the instance and the source actor are the event's.
        event.quest = *quest;
        event.quest->instance = event.instance;
        event.quest->source_actor = source_actor;
    }
    event.members.push_back(Member{owner_key, EventSide::Defender, groups_for(EventSide::Defender, true)});
    events_.push_back(event);

    // The launcher's first block (A__SPAWN_caravan_start pkt259-260): fields 2 + 4 + 8 in one, then Event_Defender on the owner. Field 8 alone when the event has no quest.
    const Info& stored = events_.back();
    const auto row = row_of(stored, stored.members.front());
    const bool told = tell_groups(owner_key, stored.instance, &stored.members.front().groups, row ? &*row : nullptr);
    events_.back().members.front().row = told && row.has_value();
    sink_.alignment_added(owner_key, alignment_of(EventSide::Defender, event.instance));
    spdlog::info("[CaravanEvent] the wagon {}'s event {} is started for {}: the owner is a Defender, in {} and {}; {}", wagon, guid_text(event.instance), owner_key,
                 CaravanEventCodec::kOwnerGroup, CaravanEventCodec::kActorAuthGroup, !told ? "field 8 NOT sent" : row ? "fields 2 + 4 + 8 sent (the row)" : "field 8 sent");
    return Started{event.instance, event.source_actor, true};
}

CaravanEvent::JoinResult CaravanEvent::join(const std::string& client_key, const QuestJoinRequest& request) {
    JoinResult result;
    const auto refuse = [&](JoinOutcome outcome) {
        result.outcome = outcome;
        spdlog::info("[CaravanEvent] {}'s join of {} is refused: {}; nothing is sent", client_key, guid_text(request.quest_instance), text(outcome));
        return result;
    };

    Info* event = find_instance(request.quest_instance);
    if (!event) return refuse(JoinOutcome::UnknownInstance);
    result.wagon = event->wagon;
    if (event->source_actor != request.source_actor) return refuse(JoinOutcome::WrongSource);

    // The client asks for ONE of the two AskToJoin groups per request (L__Defender pkt195, L__Attacker pkt205). caravan_Owner and caravan_ActorAuth are not asked for: nobody joins them.
    if (request.groups.size() != 1) return refuse(JoinOutcome::NotAGroup);
    if (request.groups.front() == CaravanEventCodec::kAttackerGroup) result.side = EventSide::Attacker;
    else if (request.groups.front() == CaravanEventCodec::kDefenderGroup) result.side = EventSide::Defender;
    else return refuse(JoinOutcome::NotAGroup);

    if (result.side == EventSide::Attacker && event->owner == client_key) return refuse(JoinOutcome::OwnerAsAttacker);
    const bool in = std::any_of(event->members.begin(), event->members.end(), [&](const Member& member) { return member.client_key == client_key; });
    if (in) return refuse(JoinOutcome::AlreadyIn);

    event->members.push_back(Member{client_key, result.side, groups_for(result.side, false)});
    const Member joined = event->members.back();
    const QuestGuid instance = event->instance;
    // Retail's order (L__Attacker pkt213 to pkt224): the answer (field 8) first, then the toast, an Attacker's row, and the ALIGNMENT LAST -- its arrival re-runs the client's nameplate builder, which reads field 8.
    const bool told = tell_groups(client_key, instance, &joined.groups);
    sink_.event_toast(client_key, EventToast::Started);
    bool row = false;
    if (const auto given = row_of(*event, joined)) row = sink_.send_event_row(client_key, *given);
    event->members.back().row = row;
    sink_.alignment_added(client_key, alignment_of(result.side, instance));
    result.outcome = JoinOutcome::Joined;
    spdlog::info("[CaravanEvent] {} joined the wagon {}'s event {} as {} ({}); field 8 {}, row {}", client_key, result.wagon, guid_text(instance), side_text(result.side), joined.groups.front(),
                 told ? "sent" : "NOT sent", row ? "sent" : "none");
    return result;
}

CaravanEvent::LeaveOutcome CaravanEvent::leave(const std::string& client_key, const QuestGuid& instance) {
    const auto quiet = [&](LeaveOutcome outcome) {
        spdlog::info("[CaravanEvent] {}'s leave of {} changes nothing: {}", client_key, guid_text(instance), text(outcome));
        return outcome;
    };
    Info* event = find_instance(instance);
    if (!event) return quiet(LeaveOutcome::UnknownInstance);
    const auto member = std::find_if(event->members.begin(), event->members.end(), [&](const Member& m) { return m.client_key == client_key; });
    if (member == event->members.end()) return quiet(LeaveOutcome::NotIn);
    if (event->owner == client_key) return quiet(LeaveOutcome::Owner);

    const EventSide side = member->side;
    const bool row = member->row;
    event->members.erase(member);
    // INFERRED (no capture answers a 951): the row is deleted (the kill's delete, fields 2 + 4), the item is deleted from field 8, then the alignment goes.
    if (row) sink_.remove_event_row(client_key, instance);
    tell_groups(client_key, instance, nullptr);
    sink_.alignment_removed(client_key, alignment_of(side, instance));
    spdlog::info("[CaravanEvent] {} left the event {} (was {}{})", client_key, guid_text(instance), side_text(side), row ? ", its row deleted" : "");
    return LeaveOutcome::Left;
}

CaravanEvent::Ended CaravanEvent::finish(size_t index, EventOutcome outcome) {
    Ended out;
    Info event = std::move(events_[index]);
    events_.erase(events_.begin() + static_cast<std::ptrdiff_t>(index));
    // Each member in retail's order (the kill, L pkt391-395 and A pkt463-470): the toast, the row's delete, the alignment off. No field 8 delete: retail sends none at an end.
    const EventToast toast = outcome == EventOutcome::Completed ? EventToast::Completed : EventToast::Failed;
    for (auto& member : event.members) {
        sink_.event_toast(member.client_key, toast);
        if (member.row) sink_.remove_event_row(member.client_key, event.instance);
        member.row = false;
        sink_.alignment_removed(member.client_key, alignment_of(member.side, event.instance));
    }
    out.wagon = std::move(event.wagon);
    out.instance = event.instance;
    out.source_actor = event.source_actor;
    out.outcome = outcome;
    out.members = std::move(event.members);
    spdlog::info("[CaravanEvent] the wagon {}'s event {} is over: {}, {} member(s) off their sides", out.wagon, guid_text(out.instance), outcome == EventOutcome::Completed ? "completed" : "failed",
                 out.members.size());
    return out;
}

std::optional<CaravanEvent::Ended> CaravanEvent::end(const std::string& wagon, EventOutcome outcome) {
    const auto it = std::find_if(events_.begin(), events_.end(), [&](const Info& event) { return event.wagon == wagon; });
    if (it == events_.end()) return std::nullopt;
    return finish(static_cast<size_t>(it - events_.begin()), outcome);
}

void CaravanEvent::disconnected(const std::string& client_key) {
    // An event whose owner is away has an empty owner: an empty key would match it.
    if (client_key.empty()) return;
    for (Info& event : events_) {
        const auto member = std::find_if(event.members.begin(), event.members.end(), [&](const Member& m) { return m.client_key == client_key; });
        if (event.owner == client_key) {
            // The owner's connection is gone, the event is not (see the header, THE OWNER'S DROP AND RELOG): its members, their sides and their alignments stay. Nothing is told: the leaving connection's own
            // list is the server's to empty, and the key is kept nowhere, so that an end while the owner is away, or a client that takes the key over, cannot reach it.
            event.owner.clear();
            if (member != event.members.end()) event.members.erase(member);
            spdlog::info("[CaravanEvent] {} owned the wagon {}'s event {} and is gone: the event goes on without its owner, with {} member(s)", client_key, event.wagon, guid_text(event.instance),
                         event.members.size());
            continue;
        }
        if (member != event.members.end()) {
            const EventSide side = member->side;
            event.members.erase(member);
            sink_.alignment_removed(client_key, alignment_of(side, event.instance));
            spdlog::info("[CaravanEvent] {} is gone: out of the event {} (was {})", client_key, guid_text(event.instance), side_text(side));
        }
    }
}

bool CaravanEvent::rebind_owner(const std::string& wagon, const std::string& owner_key) {
    if (owner_key.empty()) return false;
    Info* event = find_wagon(wagon);
    if (!event || !event->owner.empty()) return false;
    const bool member = std::any_of(event->members.begin(), event->members.end(), [&](const Member& m) { return m.client_key == owner_key; });
    if (member) {
        spdlog::warn("[CaravanEvent] the wagon {}'s event {} is not rebound to {}: that connection is a member of it already", wagon, guid_text(event->instance), owner_key);
        return false;
    }

    event->owner = owner_key;
    event->members.insert(event->members.begin(), Member{owner_key, EventSide::Defender, groups_for(EventSide::Defender, true)});
    const QuestGuid instance = event->instance;
    const std::vector<std::string> groups = event->members.front().groups;
    // As the start tells its owner (pkt259-260): fields 2 + 4 + 8 in one block (field 8 alone without a quest), then Event_Defender. The connection's keys are its own, a first send when it is new or has re-handshaken.
    const auto row = row_of(*event, event->members.front());
    const bool told = tell_groups(owner_key, instance, &groups, row ? &*row : nullptr);
    event->members.front().row = told && row.has_value();
    sink_.alignment_added(owner_key, alignment_of(EventSide::Defender, instance));
    spdlog::info("[CaravanEvent] the wagon {}'s event {} has its owner back: {} is a Defender again, in {} and {}; {}", wagon, guid_text(instance), owner_key, CaravanEventCodec::kOwnerGroup,
                 CaravanEventCodec::kActorAuthGroup, !told ? "field 8 NOT sent" : row ? "fields 2 + 4 + 8 sent (the row)" : "field 8 sent");
    return true;
}

}  // namespace aoc::net
