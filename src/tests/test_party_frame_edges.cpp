// The party frame (net/party_frame.h): a PartyFrameMember the server leaves alone
// carries level 1 and online true, and both reach the ClientUpdateGroup row and
// the paced resend -- so a row built from nothing is not a row with level 2 or
// bIsOnline clear.
#include "net/party_frame.h"
#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using aoc::net::PartyFrame;
using aoc::net::PartyFrameMember;
using aoc::protocol::emit::GroupClientData;

namespace {

struct Recorder final : aoc::net::IPartyFrameSink {
    PartyFrameMember me;
    std::vector<PartyFrameMember> party;
    std::vector<GroupClientData> sent;
    std::vector<std::string> replies, lines;
    bool accept = true;   // false: the frame cannot go out (a bot's connection, net/connection/client_state.h `bot`)
    int tries = 0;
    std::optional<PartyFrameMember> self(const std::string&) override { return me; }
    std::vector<PartyFrameMember> others(const std::string&) override { return party; }
    bool send(const std::string&, const GroupClientData& group) override {
        ++tries;
        if (!accept) return false;
        sent.push_back(group);
        return true;
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

/// The log lines that report a refused frame.
size_t refusals(const std::vector<std::string>& lines) {
    size_t n = 0;
    for (const auto& line : lines)
        if (line.find("[Party] frame not sent to ") == 0) ++n;
    return n;
}

/// A member with nothing but a name and a GUID filled in: level, alive, online,
/// health, mana, position and heading are all whatever party_frame.h:39-45
/// defaults them to.
PartyFrameMember bare(const std::string& name, uint32_t id) {
    PartyFrameMember out;
    out.name = name;
    out.guid = {0x11111111, 0x22222222, 0x33333333, id};
    return out;
}

}  // namespace

int main() {
    using namespace std::chrono_literals;
    const auto t0 = PartyFrame::Clock::time_point{} + 1h;

    // The defaults themselves, straight off the struct: level 1, online true
    // (party_frame.h:39, party_frame.h:43).
    {
        const PartyFrameMember nothing{};
        assert(nothing.level == 1);
        assert(nothing.online);
    }

    // The same defaults in the message: a member with no level, no pool and no
    // class of its own rows out as level 1 and bIsOnline set, and 0 of 0
    // reads as no health, not as a full bar (fraction(0, 0) in party_frame.cpp).
    {
        const std::vector<PartyFrameMember> others{bare("Pal", 7)};
        const auto group = PartyFrame::party(bare("Me", 6), others);
        assert(group.squads.size() == 1 && group.squads[0].members.size() == 2);
        const auto& rows = group.squads[0].members;
        assert(rows[0].name == "Me" && rows[1].name == "Pal");
        assert(rows[0].level == 1 && rows[1].level == 1);
        assert(rows[0].online && rows[1].online);
        assert(!rows[0].dead && !rows[1].dead);
        assert(rows[0].primary_class == 0 && rows[0].health_percent == 0.0f);
    }

    // Level off its default is a shown change: it is in the stats the frame
    // paces (party_frame.cpp:117), so the row goes out at once a second later,
    // not at once -- and never, if the member was already at that level.
    {
        Recorder sink;
        sink.me = bare("Me", 6);
        sink.party = {bare("Pal", 7)};
        PartyFrame frame(sink);

        frame.tick("k", t0);
        assert(sink.sent.size() == 1);
        {
            const auto& rows = sink.sent.back().squads[0].members;
            assert(rows.size() == 2);
            assert(rows[0].level == 1 && rows[1].level == 1);
            assert(rows[0].online && rows[1].online);
        }

        sink.me.level = 2;                       // 1 (the default) -> 2
        frame.tick("k", t0 + 500ms);
        assert(sink.sent.size() == 1);           // at most once a second
        frame.tick("k", t0 + 1s);
        assert(sink.sent.size() == 2);
        assert(sink.sent.back().squads[0].members[0].level == 2);
    }

    // The same for online: it is in the same stats string, so going offline
    // paces like health does, and the row that follows carries bIsOnline
    // clear while the member next to it keeps the default.
    {
        Recorder sink;
        sink.me = bare("Me", 6);
        sink.party = {bare("Pal", 7)};
        PartyFrame frame(sink);

        frame.tick("k", t0);
        assert(sink.sent.size() == 1 && sink.sent.back().squads[0].members[0].online);

        sink.me.online = false;                  // true (the default) -> false
        frame.tick("k", t0 + 500ms);
        assert(sink.sent.size() == 1);
        frame.tick("k", t0 + 1s);
        assert(sink.sent.size() == 2);
        {
            const auto& rows = sink.sent.back().squads[0].members;
            assert(!rows[0].online && rows[1].online);
        }
    }

    // A frame that cannot go out (t_d28a1681: Board MR 8's round 1 logged
    // 15,696 "[Party] frame not sent to bot:B8Ranger (the members changed)"
    // lines in under five minutes) is tried again every pass, since a client
    // may take it on the next one, but said once per change: a new member is
    // a new line, and a frame that goes out ends the refusal.
    {
        Recorder sink;
        sink.me = bare("Me", 6);
        sink.party = {bare("Pal", 7)};
        sink.accept = false;
        PartyFrame frame(sink);

        frame.tick("k", t0);
        frame.tick("k", t0 + 100ms);
        frame.tick("k", t0 + 6s);
        assert(sink.tries == 3);                 // still tried every pass
        assert(sink.sent.empty() && !frame.has_frame("k"));
        assert(refusals(sink.lines) == 1);
        assert(sink.lines[0] == "[Party] frame not sent to k (the members changed)");

        sink.party.push_back(bare("Third", 8));  // the members change again: one more line
        frame.tick("k", t0 + 7s);
        frame.tick("k", t0 + 8s);
        assert(refusals(sink.lines) == 2);

        sink.accept = true;                      // it goes out, and the frame is shown
        frame.tick("k", t0 + 9s);
        assert(sink.sent.size() == 1 && frame.has_frame("k"));
        assert(refusals(sink.lines) == 2);

        // Refused again after one went out: the solo form that would empty it,
        // once, however many passes refuse it.
        sink.accept = false;
        sink.party.clear();
        frame.tick("k", t0 + 10s);
        frame.tick("k", t0 + 11s);
        assert(refusals(sink.lines) == 3);
        assert(sink.lines.back() == "[Party] frame not sent to k (the party ended)");
        assert(frame.has_frame("k"));           // still owed its solo form
    }

    std::cout << "test_party_frame_edges: ok\n";
    return 0;
}
