#include "net/party_frame.h"
#include "net/party_frame_tick_gate.h"

#include "stats/stat_sheet.h"
#include "world/status_effects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace aoc::net {

namespace {

template <typename... Args>
std::string format(const char* pattern, Args... args) {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), pattern, args...);
    return buffer;
}

float fraction(double current, double maximum) {
    if (maximum <= 0) return 0.0f;
    return static_cast<float>(std::clamp(current / maximum, 0.0, 1.0));
}

protocol::emit::PartyMemberData row(const PartyFrameMember& member) {
    protocol::emit::PartyMemberData out;
    out.name = member.name;
    out.guid = member.guid;
    out.primary_class = PartyFrame::class_number(member.cls);
    out.online = member.online;
    out.health_percent = fraction(member.health, member.max_health);
    out.max_health = static_cast<float>(member.max_health);
    out.mana_percent = fraction(member.mana, member.max_mana);
    out.max_mana = static_cast<float>(member.max_mana);
    out.level = member.level;
    out.dead = !member.alive;
    out.location[0] = std::llround(member.x);
    out.location[1] = std::llround(member.y);
    out.location[2] = std::llround(member.z);
    out.heading = static_cast<float>(member.heading);
    return out;
}

}  // namespace

uint8_t PartyFrame::class_number(const std::string& cls) {
    return aoc::world::archetype_number(cls);
}

protocol::emit::GroupClientData PartyFrame::solo() {
    return {};
}

protocol::emit::GroupClientData PartyFrame::party(const PartyFrameMember& self,
                                                  const std::vector<PartyFrameMember>& others,
                                                  const PartyFrameGroup* real) {
    protocol::emit::GroupClientData group;
    // A GUID of the party's own, fixed for its leader: retail's is a fresh
    // FGuid the server keeps; nothing on the client reads it but this message.
    group.group = self.guid;
    group.group[0] ^= 0x50415254u;   // "PART"
    group.leader = self.guid;
    group.master_looter = self.guid;
    if (real) {
        group.group = real->group;
        group.leader = real->leader;
        group.master_looter = real->master_looter;
        group.party_settings = real->party_settings;
        group.raid_settings = real->raid_settings;
        group.type = real->type;
        // Each squad of the group, ascending, with the player first in its own (INFERRED, docs/party-frame.md:218); a squad nobody sits in is
        // not listed (the service drops an empty squad).
        for (auto squad : real->squads) {
            if (squad.number == real->self_squad) squad.members.push_back(row(self));
            for (size_t i = 0; i < real->others.size() && i < others.size(); ++i)
                if (real->others[i].squad == squad.number) squad.members.push_back(row(others[i]));
            group.squads.push_back(std::move(squad));
        }
        return group;
    }
    protocol::emit::RaidSquadData squad;
    squad.members.push_back(row(self));
    for (const auto& other : others) squad.members.push_back(row(other));
    squad.leaders.push_back(self.guid);
    group.squads.push_back(std::move(squad));
    return group;
}

std::vector<PartyFrameMember> PartyFrame::rows_of(const std::vector<PartyFrameSeat>& seats) {
    std::vector<PartyFrameMember> out;
    out.reserve(seats.size());
    for (const auto& seat : seats) {
        if (seat.row) {
            last_rows_[seat.character_id] = *seat.row;
            out.push_back(*seat.row);
            continue;
        }
        PartyFrameMember row;
        if (const auto seen = last_rows_.find(seat.character_id); seen != last_rows_.end()) {
            row = seen->second;
        } else {
            row.name = seat.name;
            row.guid = seat.guid;
        }
        row.online = false;
        out.push_back(std::move(row));
    }
    return out;
}

void PartyFrame::prune(const std::function<bool(const std::string&)>& keep) {
    for (auto it = last_rows_.begin(); it != last_rows_.end();) it = keep(it->first) ? std::next(it) : last_rows_.erase(it);
}

void PartyFrame::command(const std::string& client_key, const std::vector<std::string>& words) {
    // words[0] is "frame".
    if (words.size() < 2) {
        return sink_.reply(client_key, std::string("Party frame is ") + (on_ ? "on" : "off") +
                                           " (!party frame on|off)");
    }
    if (stats::ci_equals(words[1], "on")) on_ = true;
    else if (stats::ci_equals(words[1], "off")) on_ = false;
    else return sink_.reply(client_key, "Usage: !party frame on|off");
    sink_.log(std::string("[Party] frame ") + (on_ ? "on" : "off"));
    sink_.reply(client_key, std::string("Party frame ") + (on_ ? "on: the party shows in your party frame"
                                                               : "off: your party frame empties"));
}

bool PartyFrame::send(const std::string& client_key, const protocol::emit::GroupClientData& group,
                      const std::string& why, Shown& shown, const std::string& what) {
    if (!sink_.send(client_key, group)) {
        if (shown.refused != what) sink_.log("[Party] frame not sent to " + client_key + " (" + why + ")");
        shown.refused = what;
        return false;
    }
    shown.refused.reset();
    std::string names;
    for (const auto& squad : group.squads)
        for (const auto& member : squad.members)
            names += format("%s%s %.0f%% hp %.0f%% mana%s", names.empty() ? "" : ", ", member.name.c_str(),
                            member.health_percent * 100.0, member.mana_percent * 100.0, member.dead ? " dead" : "");
    sink_.log("[Party] frame to " + client_key + ": " + (names.empty() ? std::string("no group") : names) +
              " (" + why + ")");
    return true;
}

void PartyFrame::tick(const std::string& client_key, Clock::time_point now, bool force) {
    auto& shown = shown_[client_key];
    const bool stats_replace = sink_.member_stats_replaces_periodic_group();
    const auto live_rev = sink_.topology_revision(client_key);
    const auto rep_it = replicated_.find(client_key);
    const auto member_stats_at = rep_it != replicated_.end() ? rep_it->second.at : Clock::time_point{};
    if (PartyFrameTickGate::can_skip({
            .force = force,
            .party_shown = shown.party,
            .has_refused_send = shown.refused.has_value(),
            .stats_replace = stats_replace,
            .live_topology_rev = live_rev,
            .shown_topology_rev = shown.topology_rev,
            .now = now,
            .stats_at = shown.stats_at,
            .place_at = shown.place_at,
            .member_stats_at = member_stats_at,
            .stats_every = kStatsEvery,
            .place_every = kPlaceEvery,
            .member_stats_every = kMemberStatsEvery,
        })) {
        return;
    }
    const auto real = sink_.group(client_key);
    const auto others = real ? rows_of(real->others) : on_ ? sink_.others(client_key) : std::vector<PartyFrameMember>{};
    const auto self = (others.empty() && !real) ? std::nullopt : sink_.self(client_key);
    if (!self) {
        // Retail's solo form, once, to empty a frame this server filled.
        if (shown.party && send(client_key, solo(), on_ ? "the party ended" : "the frame is off", shown, std::string()))
            shown = {};
        return;
    }
    std::string members;
    members.reserve(self->name.size() + 160 + others.size() * 24);
    members += self->name;
    // A promotion or a new group GUID changes who leads without changing who is in the party: it is part of the key, so it resends at once.
    if (real) {
        members += '#'; members += protocol::emit::guid_text(real->group);
        members += '#'; members += protocol::emit::guid_text(real->leader);
        members += '#'; members += protocol::emit::guid_text(real->master_looter);
        members += "#t"; members += std::to_string(real->type);
        members += "#s"; members += std::to_string(real->self_squad);
        // A squad leader, a squad's shouts or the raid's settings changing resends too, like a promotion.
        for (const auto& squad : real->squads) {
            members += "#q"; members += std::to_string(squad.number);
            members += (squad.member_shouts ? '+' : '-');
            for (const auto& leader : squad.leaders) {
                members += ':';
                members += protocol::emit::guid_text(leader);
            }
        }
        members += "#r"; members += std::to_string(real->raid_settings.shout_privilege);
        members += (real->raid_settings.override_party_loot ? '+' : '-');
        members += std::to_string(real->raid_settings.loot.default_method);
        for (const uint8_t m : real->raid_settings.loot.rarity_method) { members += ','; members += std::to_string(m); }
        members += "#l"; members += (real->party_settings.member_shouts ? '+' : '-');
        members += std::to_string(real->party_settings.default_method);
        for (const uint8_t m : real->party_settings.rarity_method) { members += ','; members += std::to_string(m); }
    }
    members += '|'; members += self->name;
    for (size_t i = 0; i < others.size(); ++i) {
        members += '|'; members += others[i].name;
        if (stats_replace) members += (others[i].online ? '+' : '-');
        // Who sits in which squad is part of the key: a move changes nothing else.
        if (real && i < real->others.size()) {
            members += '@';
            members += std::to_string(real->others[i].squad);
        }
    }
    const auto build_stats = [&]() {
        std::string out;
        out.reserve((1 + others.size()) * 40);
        auto append = [&](const PartyFrameMember& m) {
            out += format("%s:%.0f/%.0f:%.0f/%.0f:%d:%d:%d;", m.name.c_str(), m.health, m.max_health, m.mana,
                          m.max_mana, m.level, m.alive ? 1 : 0, m.online ? 1 : 0);
        };
        append(*self);
        for (const auto& other : others) append(other);
        return out;
    };
    const auto build_place = [&]() {
        std::string out;
        out.reserve((1 + others.size()) * 32);
        auto append = [&](const PartyFrameMember& m) {
            out += format("%s:%.0f:%.0f:%.0f:%.0f;", m.name.c_str(), m.x / 100.0, m.y / 100.0, m.z / 100.0,
                          m.heading / 10.0);
        };
        append(*self);
        for (const auto& other : others) append(other);
        return out;
    };
    std::string stats, place;
    bool have_stats = false, have_place = false;
    std::string why;
    const bool rebuilt = force || !shown.party || members != shown.members;
    if (force) {
        why = "the party changed";
    } else if (rebuilt) {
        why = "the members changed";
    } else if (!stats_replace) {
        if (now - shown.stats_at >= kStatsEvery) {
            stats = build_stats();
            have_stats = true;
            if (stats != shown.stats) why = "health, mana or level changed";
        }
        if (why.empty() && now - shown.place_at >= kPlaceEvery) {
            place = build_place();
            have_place = true;
            if (place != shown.place) why = "someone moved";
        }
    }
    if (!why.empty() && send(client_key, party(*self, others, real ? &*real : nullptr), why, shown, members)) {
        if (!have_stats) stats = build_stats();
        if (!have_place) place = build_place();
        shown.party = true;
        shown.members = std::move(members);
        shown.stats = std::move(stats);
        shown.place = std::move(place);
        shown.stats_at = now;
        shown.place_at = now;
        shown.topology_rev = live_rev;
        // A new group on the client, rows from the 300 that the map has not heard of: everyone goes out again.
        if (rebuilt)
            for (auto& entry : replicated_[client_key].members) entry.second.second.clear();
    }
    // Only after a 300 went out: the client applies a member's stats to the group it holds, and ignores a member it does not.
    if (shown.party) {
        if (!shown.refused.has_value()) shown.topology_rev = live_rev;
        send_member_stats(client_key, others, now);
    }
}

void PartyFrame::send_member_stats(const std::string& client_key, const std::vector<PartyFrameMember>& others,
                                   Clock::time_point now) {
    auto& sent = replicated_[client_key];
    if (now - sent.at < kMemberStatsEvery) return;
    protocol::emit::MemberStatsDelta delta;
    std::vector<std::pair<std::string, std::string>> carried;
    for (const auto& other : others) {
        if (!other.online) continue;   // an offline member's row is the last one seen: nothing of it changes
        const auto data = row(other);
        const auto what = format("%.6f:%.0f:%.6f:%.0f:%d:%d:%lld:%lld:%lld:%.2f", data.health_percent, data.max_health,
                                 data.mana_percent, data.max_mana, data.level, data.dead ? 1 : 0,
                                 static_cast<long long>(data.location[0]), static_cast<long long>(data.location[1]),
                                 static_cast<long long>(data.location[2]), data.heading);
        const auto key = protocol::emit::guid_text(data.guid);
        auto [seen, fresh] = sent.members.try_emplace(key);
        if (fresh) seen->second.first = static_cast<uint32_t>(sent.members.size());   // ids from 1, as retail's
        if (seen->second.second == what) continue;
        delta.items.push_back({seen->second.first, data});
        carried.emplace_back(key, what);
    }
    if (delta.items.empty()) return;
    sent.at = now;   // a refused delta is tried again at the pace, not every pass
    delta.base_key = static_cast<int32_t>(sent.key);
    delta.array_key = sent.key + 1;
    if (!sink_.send_member_stats(client_key, delta)) return;
    sent.key = delta.array_key;
    for (const auto& [key, what] : carried) sent.members[key].second = what;
}

}  // namespace aoc::net
