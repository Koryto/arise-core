// The party frame (net/party_frame.h): on from the start; sent at once
// when the members change, at most once a second for health and mana, every
// five seconds for positions; the solo form once when the party empties or
// the frame goes off. The other members' PlayerStatsReplication, changed ones
// only, every two seconds (issue #756: the map markers froze without it).
// Against a recording sink, no server.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/party_frame.h"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <vector>

namespace {
thread_local bool g_count_allocs = false;
thread_local size_t g_allocs = 0;
}

void* operator new(std::size_t size) {
    if (g_count_allocs) ++g_allocs;
    if (size == 0) size = 1;
    void* p = std::malloc(size);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

using aoc::net::PartyFrame;
using aoc::net::PartyFrameMember;
using aoc::net::PartyFrameSeat;
using aoc::protocol::emit::GroupClientData;

namespace {

struct Recorder final : aoc::net::IPartyFrameSink {
    PartyFrameMember me;
    std::vector<PartyFrameMember> party;
    std::vector<GroupClientData> sent;
    std::optional<aoc::net::PartyFrameGroup> real;   // the identity of a real party, for key "k"
    std::vector<std::string> replies, lines;
    std::optional<aoc::net::PartyFrameGroup> group(const std::string& key) override { return key == "k" ? real : std::nullopt; }
    std::optional<PartyFrameMember> self(const std::string&) override { return me; }
    std::vector<PartyFrameMember> others(const std::string& key) override {
        return key == "k" ? party : std::vector<PartyFrameMember>{};
    }
    bool send(const std::string&, const GroupClientData& group) override {
        sent.push_back(group);
        return true;
    }
    std::vector<aoc::protocol::emit::MemberStatsDelta> stats;
    bool stats_refused = false;
    bool stats_replace_periodic = false;
    bool member_stats_replaces_periodic_group() const override { return stats_replace_periodic; }
    bool send_member_stats(const std::string&, const aoc::protocol::emit::MemberStatsDelta& delta) override {
        if (stats_refused) return false;
        stats.push_back(delta);
        return true;
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

// A real party's identity: one squad, led by `squad_leader`.
aoc::net::PartyFrameGroup real_group(const aoc::protocol::emit::GroupGuid& group, const aoc::protocol::emit::GroupGuid& leader,
                                     const aoc::protocol::emit::GroupGuid& master_looter, const aoc::protocol::emit::GroupGuid& squad_leader) {
    aoc::net::PartyFrameGroup out;
    out.group = group;
    out.leader = leader;
    out.master_looter = master_looter;
    aoc::protocol::emit::RaidSquadData squad;
    squad.leaders = {squad_leader};
    out.squads.push_back(squad);
    return out;
}

PartyFrameMember member(const std::string& name, const std::string& cls, uint32_t id) {
    PartyFrameMember out;
    out.name = name;
    out.cls = cls;
    out.guid = {0x11111111, 0x22222222, 0x33333333, id};
    out.level = 25;
    out.health = 800;
    out.max_health = 1000;
    out.x = 100000;
    return out;
}

}  // namespace

int main() {
    using namespace std::chrono_literals;
    Recorder sink;
    sink.me = member("Muffzz", "Bard", 1);
    sink.me.mana = 500;
    sink.me.max_mana = 2000;
    PartyFrame frame(sink);
    const auto t0 = PartyFrame::Clock::time_point{} + 1h;

    // On from the start: a party with nobody in it sends nothing, and
    // `!party add` alone fills the frame (Bard final check, 2026-09-27: Buddy
    // joined and no frame showed, because nothing sent `!party frame on`).
    frame.tick("k", t0);
    assert(sink.sent.empty());
    sink.party = {member("Buddy", "Cleric", 2)};
    frame.tick("k", t0);
    assert(sink.sent.size() == 1);
    assert(frame.has_frame("k") && !frame.has_frame("stranger"));
    frame.tick("stranger", t0);
    assert(sink.sent.size() == 1 && !frame.has_frame("stranger"));
    sink.sent.clear();
    frame.command("k", {"frame", "off"});
    frame.tick("k", t0);
    sink.sent.clear();

    frame.command("k", {"frame", "on"});
    assert(sink.lines.back() == "[Party] frame on");
    frame.tick("k", t0);
    assert(sink.sent.size() == 1);
    {
        const auto& group = sink.sent.back();
        assert(group.leader == sink.me.guid && group.master_looter == sink.me.guid);
        assert(group.group != sink.me.guid && group.group[1] == sink.me.guid[1]);
        assert(group.squads.size() == 1 && group.squads[0].number == 1);
        const auto& rows = group.squads[0].members;
        assert(rows.size() == 2 && rows[0].name == "Muffzz" && rows[1].name == "Buddy");
        assert(rows[0].primary_class == 2 && rows[1].primary_class == 3);   // Bard, Cleric
        assert(rows[0].health_percent == 0.8f && rows[0].mana_percent == 0.25f && rows[0].max_mana == 2000.0f);
        // A bot's body has no mana to read: 0 of 0, not an invented pool.
        assert(rows[1].mana_percent == 0.0f && rows[1].max_mana == 0.0f);
        assert(rows[1].location[0] == 100000 && rows[1].level == 25 && !rows[1].dead);
        assert(group.squads[0].leaders.size() == 1 && group.squads[0].leaders[0] == sink.me.guid);
    }

    // Nothing changed: nothing sent.
    frame.tick("k", t0 + 100ms);
    assert(sink.sent.size() == 1);

    // Buddy healed: at most once a second.
    sink.party[0].health = 900;
    frame.tick("k", t0 + 500ms);
    assert(sink.sent.size() == 1);
    frame.tick("k", t0 + 1s);
    assert(sink.sent.size() == 2 && sink.sent.back().squads[0].members[1].health_percent == 0.9f);

    // Moving alone: every five seconds.
    sink.party[0].x += 1000;
    frame.tick("k", t0 + 3s);
    assert(sink.sent.size() == 2);
    frame.tick("k", t0 + 6s);
    assert(sink.sent.size() == 3);

    // A member joining goes out at once.
    sink.party.push_back(member("Other", "Mage", 3));
    frame.tick("k", t0 + 6s + 10ms);
    assert(sink.sent.size() == 4 && sink.sent.back().squads[0].members.size() == 3);

    // The party emptied: the solo form, once.
    sink.party.clear();
    frame.tick("k", t0 + 7s);
    assert(sink.sent.size() == 5);
    assert(sink.sent.back().squads.empty());
    assert(!frame.has_frame("k"));
    assert(sink.sent.back().group == aoc::protocol::emit::GroupGuid{});
    frame.tick("k", t0 + 8s);
    assert(sink.sent.size() == 5);

    // Switched off with a party shown: the frame empties once.
    sink.party = {member("Buddy", "Cleric", 2)};
    frame.tick("k", t0 + 9s);
    assert(sink.sent.size() == 6);
    frame.command("k", {"frame", "off"});
    frame.tick("k", t0 + 10s);
    assert(sink.sent.size() == 7 && sink.sent.back().squads.empty());
    frame.tick("k", t0 + 11s);
    assert(sink.sent.size() == 7);

    assert(PartyFrame::class_number("mage") == 8 && PartyFrame::class_number("Ranger") == 1);
    assert(PartyFrame::class_number("Goblin") == 0);
    frame.command("k", {"frame"});
    assert(sink.replies.back().find("off") != std::string::npos);

    // ---- A real party (features/party): the group identity travels with the frame (docs/party-frame.md, capture #284) ----
    {
        Recorder r;
        r.me = member("Muffzz", "Bard", 1);
        const aoc::protocol::emit::GroupGuid party_guid{0xabc00001u, 1, 0x12345678u, 2};
        r.real = real_group(party_guid, r.me.guid, r.me.guid, r.me.guid);
        PartyFrame f(r);
        f.command("k", {"frame", "off"});   // a real party shows whatever `!party frame` says

        // A party of ONE (#284: the inviter's 1168-bit update, leader = master looter = self, one squad, one member).
        f.tick("k", t0);
        assert(r.sent.size() == 1 && f.has_frame("k"));
        {
            const auto& g = r.sent.back();
            assert(g.group == party_guid && g.group != r.me.guid);
            assert(g.leader == r.me.guid && g.master_looter == r.me.guid);
            assert(g.squads.size() == 1 && g.squads[0].number == 1 && g.squads[0].members.size() == 1);
            assert(g.squads[0].members[0].name == "Muffzz" && g.squads[0].members[0].online);
            assert(g.squads[0].leaders.size() == 1 && g.squads[0].leaders[0] == r.me.guid);
        }
        f.tick("k", t0 + 100ms);
        assert(r.sent.size() == 1);   // nothing changed

        // The second member joins (a seat with its live row): both rows, the identity unchanged.
        const auto buddy = member("Buddy", "Cleric", 2);
        r.real->others = {PartyFrameSeat{"B", "Buddy", buddy.guid, 1, buddy}};
        f.tick("k", t0 + 200ms);
        assert(r.sent.size() == 2 && r.sent.back().squads[0].members.size() == 2 && r.sent.back().group == party_guid);
        assert(r.sent.back().squads[0].members[1].online);

        // A promotion changes only the leader: resent at once, MasterLooterGuid and the squad leader stay (#297).
        r.real->leader = r.real->others[0].guid;
        f.tick("k", t0 + 300ms);
        assert(r.sent.size() == 3);
        assert(r.sent.back().leader == buddy.guid && r.sent.back().master_looter == r.me.guid);
        assert(r.sent.back().squads[0].leaders[0] == r.me.guid && r.sent.back().group == party_guid);
        f.tick("k", t0 + 400ms);
        assert(r.sent.size() == 3);

        // A member that went offline (the seat has no row): bIsOnline 0, the last name, class and level kept (within the stats pacing of a second).
        r.real->others[0].row.reset();
        f.tick("k", t0 + 500ms);
        assert(r.sent.size() == 3);
        f.tick("k", t0 + 1300ms);
        assert(r.sent.size() == 4);
        {
            const auto& rows = r.sent.back().squads[0].members;
            assert(rows.size() == 2 && rows[1].name == "Buddy" && !rows[1].online && rows[0].online);
            assert(rows[1].primary_class == 3 && rows[1].level == 25 && rows[1].guid == buddy.guid && rows[1].health_percent == 0.8f);
        }

        // A new group GUID with the same members resends too.
        r.real->group[3] ^= 1;
        f.tick("k", t0 + 1400ms);
        assert(r.sent.size() == 5 && r.sent.back().group == r.real->group);

        // A forced send goes out whatever the pacing says, and the next tick does not repeat it.
        f.tick("k", t0 + 1500ms, true);
        assert(r.sent.size() == 6);
        f.tick("k", t0 + 1600ms);
        assert(r.sent.size() == 6);

        // The party ended (the registry holds none): the solo form once, then nothing.
        r.real.reset();
        f.tick("k", t0 + 2s);
        assert(r.sent.size() == 7 && r.sent.back().squads.empty() && r.sent.back().group == aoc::protocol::emit::GroupGuid{});
        assert(!f.has_frame("k"));
        f.tick("k", t0 + 3s);
        assert(r.sent.size() == 7);
    }

    // ---- A raid: type, squads ascending, the receiver first in its own squad, per-squad leaders and shouts, the raid's settings (#527) ----
    {
        Recorder r;
        r.me = member("Muffzz", "Bard", 1);
        const auto a = member("Aaa", "Cleric", 2), b = member("Bbb", "Mage", 3), c = member("Ccc", "Tank", 4);
        auto raid = real_group({0xabc00001u, 1, 0x12345678u, 2}, r.me.guid, r.me.guid, r.me.guid);
        raid.type = 1;
        raid.self_squad = 2;
        raid.squads[0].number = 1;
        raid.squads[0].leaders = {a.guid};
        aoc::protocol::emit::RaidSquadData second;
        second.number = 2;
        second.leaders = {r.me.guid};
        second.member_shouts = false;
        raid.squads.push_back(second);
        raid.others = {PartyFrameSeat{"A", "Aaa", a.guid, 1, a}, PartyFrameSeat{"B", "Bbb", b.guid, 2, b}, PartyFrameSeat{"C", "Ccc", c.guid, 1, c}};
        raid.raid_settings.shout_privilege = 1;
        r.real = raid;
        PartyFrame f(r);
        f.tick("k", t0);
        assert(r.sent.size() == 1);
        {
            const auto& g = r.sent.back();
            assert(g.type == 1 && g.squads.size() == 2 && g.raid_settings.shout_privilege == 1);
            assert(g.squads[0].number == 1 && g.squads[0].members.size() == 2 && g.squads[0].members[0].name == "Aaa" && g.squads[0].members[1].name == "Ccc");
            assert(g.squads[0].leaders == std::vector<aoc::protocol::emit::GroupGuid>{a.guid} && g.squads[0].member_shouts);
            assert(g.squads[1].number == 2 && g.squads[1].members.size() == 2 && g.squads[1].members[0].name == "Muffzz" && g.squads[1].members[1].name == "Bbb");
            assert(g.squads[1].leaders[0] == r.me.guid && !g.squads[1].member_shouts);
        }
        f.tick("k", t0 + 100ms);
        assert(r.sent.size() == 1);   // nothing changed
        // A move between squads changes only the seat's squad: resent at once.
        r.real->others[1].squad = 1;
        f.tick("k", t0 + 200ms);
        assert(r.sent.size() == 2 && r.sent.back().squads[0].members.size() == 3 && r.sent.back().squads[1].members.size() == 1);
        // A new squad leader, the shouts of a squad, the raid's settings and the type each resend.
        r.real->squads[0].leaders = {c.guid};
        f.tick("k", t0 + 300ms);
        assert(r.sent.size() == 3 && r.sent.back().squads[0].leaders[0] == c.guid);
        r.real->squads[1].member_shouts = true;
        f.tick("k", t0 + 400ms);
        assert(r.sent.size() == 4 && r.sent.back().squads[1].member_shouts);
        r.real->raid_settings.shout_privilege = 0;
        f.tick("k", t0 + 500ms);
        assert(r.sent.size() == 5 && r.sent.back().raid_settings.shout_privilege == 0);
        r.real->type = 0;
        f.tick("k", t0 + 600ms);
        assert(r.sent.size() == 6 && r.sent.back().type == 0);
        // A party (type 0, one squad) is unchanged: the receiver first, the others after it.
        auto party = real_group({0xabc00001u, 1, 0x12345678u, 2}, r.me.guid, r.me.guid, r.me.guid);
        party.others = {PartyFrameSeat{"A", "Aaa", a.guid, 1, a}};
        r.real = party;
        f.tick("k", t0 + 700ms);
        assert(r.sent.size() == 7 && r.sent.back().squads.size() == 1 && r.sent.back().squads[0].members.size() == 2 && r.sent.back().squads[0].members[0].name == "Muffzz");
    }

    // An offline member never seen online: its row comes from the seat's name and GUID (online 0, no class, level 1); prune with the character
    // kept leaves a cached row alone, prune without it drops the row so the next offline tick falls back to name and GUID.
    {
        Recorder r;
        r.me = member("Muffzz", "Bard", 1);
        const aoc::protocol::emit::GroupGuid ghost_guid{0xdead0001u, 2, 3, 4};
        r.real = real_group({0xabc00001u, 1, 0x12345678u, 2}, r.me.guid, r.me.guid, r.me.guid);
        r.real->others = {PartyFrameSeat{"G", "Ghost", ghost_guid, 1, std::nullopt}};
        PartyFrame f(r);
        f.tick("k", t0);
        assert(r.sent.size() == 1);
        {
            const auto& rows = r.sent.back().squads[0].members;
            assert(rows.size() == 2 && rows[0].online && rows[1].name == "Ghost" && rows[1].guid == ghost_guid && !rows[1].online);
            assert(rows[1].primary_class == 0 && rows[1].level == 1 && rows[1].max_health == 0.0f);
        }

        // Seen online once, then offline: the cached row is shown.
        const auto buddy = member("Buddy", "Cleric", 2);
        r.real->others = {PartyFrameSeat{"B", "Buddy", buddy.guid, 1, buddy}};
        f.tick("k", t0 + 1s);
        assert(r.sent.size() == 2 && r.sent.back().squads[0].members[1].online);
        r.real->others[0].row.reset();
        f.tick("k", t0 + 2s);
        assert(r.sent.size() == 3);
        {
            const auto& row = r.sent.back().squads[0].members[1];
            assert(!row.online && row.primary_class == 3 && row.level == 25);
        }

        // prune keeping "B" changes nothing; prune without it drops the cached row: name and GUID again (members key unchanged, stats differ).
        f.prune([](const std::string& id) { return id == "B"; });
        f.tick("k", t0 + 4s);
        assert(r.sent.size() == 3);
        f.prune([](const std::string&) { return false; });
        f.tick("k", t0 + 6s);
        assert(r.sent.size() == 4);
        {
            const auto& row = r.sent.back().squads[0].members[1];
            assert(row.name == "Buddy" && row.guid == buddy.guid && !row.online && row.primary_class == 0 && row.level == 1);
        }
    }

    // Without an identity the bots' party is unchanged: its own group GUID (the leader's with "PART" xor-ed in), the player as leader.
    {
        Recorder r;
        r.me = member("Muffzz", "Bard", 1);
        r.party = {member("Buddy", "Cleric", 2)};
        PartyFrame f(r);
        f.tick("k", t0);
        assert(r.sent.size() == 1 && r.sent.back().group[0] == (r.me.guid[0] ^ 0x50415254u) && r.sent.back().leader == r.me.guid);
    }

    // PlayerStatsReplication (issue #756): the map and minimap move a member's marker on it, not on the 300.
    {
        Recorder r;
        r.me = member("Muffzz", "Bard", 1);
        r.real = real_group({7, 7, 7, 7}, r.me.guid, r.me.guid, r.me.guid);
        const auto buddy = member("Buddy", "Cleric", 2), other = member("Other", "Mage", 3);
        r.real->others = {PartyFrameSeat{"B", "Buddy", buddy.guid, 1, buddy}, PartyFrameSeat{"O", "Other", other.guid, 1, other}};
        PartyFrame f(r);
        // Not before the 300: the client applies stats only to a member of the group it holds.
        r.stats_refused = true;
        f.tick("k", t0);
        assert(r.sent.size() == 1 && r.stats.empty());
        r.stats_refused = false;
        f.tick("k", t0 + 1s);
        assert(r.stats.empty());   // the refused try set the pace
        f.tick("k", t0 + 2s);
        // Both others, never the receiving player, ids from 1, the first delta on base 0.
        assert(r.stats.size() == 1);
        {
            const auto& d = r.stats.back();
            assert(d.array_key == 1 && d.base_key == 0 && d.items.size() == 2);
            assert(d.items[0].id == 1 && d.items[0].member.guid == buddy.guid && d.items[0].member.location[0] == 100000);
            assert(d.items[1].id == 2 && d.items[1].member.guid == other.guid);
            assert(d.items[0].member.health_percent == 0.8f && d.items[0].member.level == 25);
        }
        // Nothing changed: nothing more.
        f.tick("k", t0 + 5s);
        assert(r.stats.size() == 1);
        // Buddy walks off, as far as he likes (no relevancy here): only he goes out, at the pace, keyed on the last delta.
        r.real->others[0].row->x += 50000;
        f.tick("k", t0 + 5s + 10ms);
        assert(r.stats.size() == 2 && r.stats.back().items.size() == 1);
        assert(r.stats.back().items[0].id == 1 && r.stats.back().items[0].member.location[0] == 150000);
        assert(r.stats.back().array_key == 2 && r.stats.back().base_key == 1);
        r.real->others[0].row->x += 50000;
        f.tick("k", t0 + 6s);
        assert(r.stats.size() == 2);
        f.tick("k", t0 + 7s + 10ms);
        assert(r.stats.size() == 3 && r.stats.back().items[0].member.location[0] == 200000 && r.stats.back().base_key == 2);
        // Offline: no stats for it. A refused delta keeps what it carried for the next try.
        r.real->others[1].row.reset();
        r.real->others[0].row->x += 100;
        r.stats_refused = true;
        f.tick("k", t0 + 10s);
        r.stats_refused = false;
        f.tick("k", t0 + 12s);
        assert(r.stats.size() == 4 && r.stats.back().items.size() == 1 && r.stats.back().items[0].id == 1);
        assert(r.stats.back().array_key == 4 && r.stats.back().base_key == 3);
        // A new group on the client (a member joins): everyone online goes out again, under the same ids.
        r.real->others[1].row = other;
        const auto third = member("Third", "Tank", 4);
        r.real->others.push_back(PartyFrameSeat{"T", "Third", third.guid, 1, third});
        f.tick("k", t0 + 14s);
        assert(r.sent.back().squads[0].members.size() == 4);
        assert(r.stats.size() == 5 && r.stats.back().items.size() == 3);
        assert(r.stats.back().items[0].id == 1 && r.stats.back().items[1].id == 2 && r.stats.back().items[2].id == 3);
        // The party ends and forms again on the same connection: the keys go on climbing, the ids stay.
        const auto group = r.real;
        r.real.reset();
        f.tick("k", t0 + 15s);
        assert(r.sent.back().squads.empty());
        r.real = group;
        f.tick("k", t0 + 16s);
        assert(r.stats.size() == 6 && r.stats.back().array_key == 6 && r.stats.back().base_key == 5);
        assert(r.stats.back().items.size() == 3 && r.stats.back().items[2].id == 3);
    }

    // 40-player raid steady-state: ticks inside the kStatsEvery / kPlaceEvery window must not format per-member
    // stats or place strings, while still recording both snapshots whenever a stats-triggered send fires.
    {
        Recorder r;
        r.me = member("RaidLeader", "Tank", 1);
        r.real = real_group({9, 9, 9, 9}, r.me.guid, r.me.guid, r.me.guid);
        for (uint32_t i = 2; i <= 40; ++i) {
            auto m = member("Member" + std::to_string(i), "Mage", i);
            r.real->others.push_back(PartyFrameSeat{"id-" + std::to_string(i), m.name, m.guid, 1, m});
        }
        PartyFrame f(r);
        f.tick("k", t0);
        assert(r.sent.size() == 1);

        // Baseline: how many allocations fetching the sink's group() + self() alone costs.
        g_allocs = 0;
        g_count_allocs = true;
        {
            const auto g = r.group("k");
            const auto s = r.self("k");
            assert(g && s);
        }
        g_count_allocs = false;
        const size_t sink_allocs = g_allocs;

        // Tick inside the 1s/5s cadence window (no member change, no stats/place due):
        // must not run 80 per-member snprintf/format string allocations.
        g_allocs = 0;
        g_count_allocs = true;
        f.tick("k", t0 + 100ms);
        g_count_allocs = false;
        const size_t tick_allocs = g_allocs;
        assert(r.sent.size() == 1);
        assert(tick_allocs <= sink_allocs + 60 && "idle raid PartyFrame::tick must skip stats/place formatting before cadence is due");

        // Equivalence: move + HP change both happen before t0 + 1s; at t0 + 1s stats send saves the new place too,
        // so at t0 + 6s with no further movement nothing extra is sent.
        r.real->others[0].row->health = 700;
        r.real->others[0].row->x += 2000;
        f.tick("k", t0 + 1s);
        assert(r.sent.size() == 2);
        f.tick("k", t0 + 6s);
        assert(r.sent.size() == 2);
        // Further movement alone goes out once 5s after the last send (t0 + 1s + 5s = t0 + 6s, already past if moved after).
        r.real->others[0].row->x += 2000;
        f.tick("k", t0 + 6s + 10ms);
        assert(r.sent.size() == 3);
    }

    // #1525/#1530/#1563: when PlayerStatsReplication replaces periodic 300s, HP/position ticks send only
    // MemberStatsDelta (never full 300 resets that snap back the loot UI), while party_settings and online
    // changes still emit 300 immediately.
    {
        Recorder r;
        r.stats_replace_periodic = true;
        r.me = member("Muffzz", "Bard", 1);
        const auto buddy = member("Buddy", "Cleric", 2);
        r.real = real_group({8, 8, 8, 8}, r.me.guid, r.me.guid, r.me.guid);
        r.real->others = {PartyFrameSeat{"B", "Buddy", buddy.guid, 1, buddy}};
        PartyFrame f(r);
        f.tick("k", t0);
        assert(r.sent.size() == 1 && r.stats.size() == 1);
        // Health + position change: 300 stays at 1, MemberStatsDelta updates on its 2 s cadence.
        r.real->others[0].row->health = 500;
        r.real->others[0].row->x += 12000;
        f.tick("k", t0 + 2s);
        assert(r.sent.size() == 1 && r.stats.size() == 2);
        f.tick("k", t0 + 10s);
        assert(r.sent.size() == 1);
        // Party loot settings change emits 300 immediately.
        r.real->party_settings.default_method = 2;
        f.tick("k", t0 + 10s + 10ms);
        assert(r.sent.size() == 2 && r.sent.back().party_settings.default_method == 2);
        // Online -> offline transition emits 300 immediately.
        r.real->others[0].row.reset();
        f.tick("k", t0 + 10s + 20ms);
        assert(r.sent.size() == 3 && !r.sent.back().squads[0].members[1].online);
    }

    std::cout << "test_party_frame: ok\n";
    return 0;
}
