// NodeMayorService (src/features/nodes/net/node_mayor_service.h, docs/chat-commands.md "!setmayor", docs/re-mayor-and-
// buildings.md "The mayor gate") against a fake sink: one write path for `!mayor` and `!setmayor`, so the stored row,
// the connection and the node table agree. The fake sink keeps player.node_roles as a map and, like NodeRoleStore::save
// (character_state_store.h), clears the mayor column of whoever else held the node inside save_roles. No database, no
// GameServer. Also pins by reading node_commands.inl that both handlers go through the service and write nothing
// themselves (GameServer cannot be built in a test).
#include "features/nodes/net/node_mayor_service.h"
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::net::world_state;
using aoc::net::ConnectionRef;
using aoc::storage::pg::NodeRoles;
using aoc::world::CityNodeRecord;
using aoc::world::NodeMayor;

namespace {

constexpr int64_t kJoeva = 0x62d025765679LL;           // Verra_RVR_Joeva, the node of the citizenship captures
constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL;   // a second node
constexpr int64_t kThird = 0x5429e4344e3f00a9LL;       // a third guid; only its being nonzero and different matters

struct Send {
    std::string key;
    int64_t mayor = 0, citizen = 0;
    bool operator==(const Send&) const = default;
};

struct FakeSink : INodeMayorSink {
    std::map<std::string, NodeRoles> rows;          // player.node_roles as stored
    std::map<std::string, std::string> names;       // character id -> name, for mayors()
    std::map<std::string, ClientState> clients;     // online characters, by id
    std::set<std::string> unreadable;               // ids whose stored row cannot be read
    std::map<std::string, NodeRoles> cache;         // CharacterPersistence's node_roles cache, as the service leaves it
    bool mayors_throw = false;
    bool save_ok = true;
    bool send_ok = true;
    CharacterLookup lookup;

    std::vector<std::string> events;                // "read:<id>", "save:<id>", "send:<id>", "node:<guid>:<id or ->"
    std::vector<std::string> reads;
    std::vector<Send> sends;
    std::vector<std::pair<int64_t, std::optional<NodeMayor>>> node_table;
    int saves = 0;

    std::optional<NodeRoles> stored_roles(const std::string& id) override {
        events.push_back("read:" + id);
        reads.push_back(id);
        if (unreadable.count(id)) return std::nullopt;
        return cache[id] = rows[id];  // no row = the default {0, 0} row, as NodeRoleStore::load answers; reload_node_roles caches it
    }
    bool save_roles(const std::string& id, const NodeRoles& roles) override {
        if (!save_ok) return false;
        events.push_back("save:" + id);
        ++saves;
        if (roles.mayor)  // NodeRoleStore::save: one mayor per node, the demoted one stays a citizen
            for (auto& [other, row] : rows)
                if (other != id && row.mayor == roles.mayor) row.mayor = 0;
        rows[id] = roles;
        cache[id] = roles;
        return true;
    }
    std::map<int64_t, NodeMayor> mayors() override {
        if (mayors_throw) throw std::runtime_error("mayors unreadable (test)");
        std::map<int64_t, NodeMayor> out;
        for (const auto& [id, row] : rows)
            if (row.mayor) out[row.mayor] = NodeMayor{id, names.count(id) ? names[id] : id};
        return out;
    }
    void set_node_mayor(int64_t node, std::optional<NodeMayor> mayor) override {
        events.push_back("node:" + std::to_string(node) + ":" + (mayor ? mayor->character_id : "-"));
        node_table.emplace_back(node, std::move(mayor));
    }
    std::optional<ConnectionRef> connection_of(const std::string& id) override {
        const auto it = clients.find(id);
        if (it == clients.end()) return std::nullopt;
        return ConnectionRef{"key-" + id, &it->second};
    }
    bool send_node_roles(ClientState&, const std::string& key, int64_t mayor, int64_t citizen) override {
        events.push_back("send:" + key);
        sends.push_back({key, mayor, citizen});
        return send_ok;
    }
    NodeRoles cached_roles(const std::string& id) override { return cache[id]; }
    void adopt_roles(const std::string& id, const NodeRoles& roles) override { cache[id] = roles; }
    CharacterLookup character_named(const std::string&) override { return lookup; }

    // An online character the way test_member_status_gate.cpp:238-240 arms one: the OwnerInfo exported and the pawn
    // channel ready, so a send is owed. `offered` true is a connection whose login already resolved once (the usual
    // case when a command arrives), so an explicit {0, 0} goes out instead of being skipped.
    void connect(const std::string& id) {
        auto& cs = clients[id];
        cs.owner_info_exported = true;
        cs.character_replication.initialized(1, std::chrono::steady_clock::now());
        cs.node_roles.offered = true;
        cs.node_roles.sent = true;  // login delivered the stored pair
    }
    size_t count(const std::string& what) const {
        size_t n = 0;
        for (const auto& event : events) n += event == what;
        return n;
    }
    bool happened(const std::string& what) const { return count(what) > 0; }
    size_t index_of(const std::string& what) const {
        for (size_t i = 0; i < events.size(); ++i)
            if (events[i] == what) return i;
        return events.size();
    }
    // Nothing was written anywhere: no save, no send, no node-table change.
    bool untouched() const { return saves == 0 && sends.empty() && node_table.empty(); }
};

CityNodeRecord node_record(int64_t guid, const std::string& label) {
    CityNodeRecord record;
    record.guid = guid;
    record.node_name = label;
    return record;
}

bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

// The text of one `table.add({"!name", ...})` registration in node_commands.inl: from its opening to the first `}});`
// that closes it (the handler's lambda and the entry's brace).
std::string handler_body(const std::string& source, const std::string& from) {
    const auto at = source.find(from);
    assert(at != std::string::npos);
    const auto end = source.find("}});", at);
    assert(end != std::string::npos);
    return source.substr(at, end - at);
}

}  // namespace

int main() {
    const CityNodeRecord joeva = node_record(kJoeva, "Joeva");
    const CityNodeRecord kal = node_record(kKalTorhum, "Kal Torhum");
    const MayorCandidate ann{"id-ann", "Ann"};
    const MayorCandidate bob{"id-bob", "Bob"};

    // The citizenship columns a character carries that an appointment must not wipe (docs/citizenship.md section 5).
    NodeRoles member;
    member.citizen = kKalTorhum;
    member.cooldown_end = 5555;
    member.dues_due_at = 6666;
    member.join_order = 4;
    member.dues_paid = 3;
    member.dues_required = 9;
    member.level_impact = 1.5;
    member.rank_impact = 2.5;

    // (a) An online character appoints itself: citizen = mayor = node, the dues start over for a changed citizen node
    // while the cooldown stays, the connection is re-armed and told (node, node), the node table gets the mayor.
    {
        FakeSink sink;
        sink.rows[ann.id] = member;
        sink.connect(ann.id);
        auto& cs = sink.clients[ann.id];
        const auto answer = NodeMayorService(sink).appoint(ann, &joeva, true);
        assert(answer.ok && answer.lines.size() == 1 && answer.lines[0] == "Citizen and mayor of Joeva");
        const auto& row = sink.rows[ann.id];
        assert(row.citizen == kJoeva && row.mayor == kJoeva);
        assert(row.cooldown_end == 5555);  // kept
        assert(row.dues_due_at == 0 && row.join_order == 0 && row.dues_paid == 0 && row.dues_required == 0);
        assert(row.level_impact == 1.0 && row.rank_impact == 1.0);
        const Send want{"key-id-ann", kJoeva, kJoeva};
        assert(sink.sends.size() == 1 && sink.sends[0] == want);
        assert(cs.node_roles.sent && !cs.node_roles_owed());  // re-armed, then delivered
        assert(sink.node_table.size() == 1 && sink.node_table[0].first == kJoeva);
        assert(sink.node_table[0].second.has_value());
        const NodeMayor appointed = *sink.node_table[0].second;
        assert(appointed.character_id == ann.id && appointed.name == ann.name);
        // The database first, then the connection, then the node table.
        assert(sink.index_of("save:id-ann") < sink.index_of("send:key-id-ann"));
        assert(sink.index_of("send:key-id-ann") < sink.index_of("node:" + std::to_string(kJoeva) + ":id-ann"));
        std::cout << "  [ok] online self appoint: row, dues reset, cooldown kept, (node, node) sent, node table set\n";
    }

    // (a2) A send that does not go out leaves the pair owed for the heartbeat's retry (ClientState::offer_node_roles).
    {
        FakeSink sink;
        sink.connect(ann.id);
        sink.send_ok = false;
        const auto answer = NodeMayorService(sink).appoint(ann, &joeva);
        assert(answer.ok);  // the row is stored; the delivery is the heartbeat's to finish
        auto& cs = sink.clients[ann.id];
        assert(!cs.node_roles.sent && cs.node_roles_owed());
        assert(sink.sends.size() == 1);
        std::cout << "  [ok] a failed send stays owed: node_roles.sent re-armed and not set\n";
    }

    // (b) The appointee was the mayor of another node: that node loses its mayor, before the new one is set.
    {
        FakeSink sink;
        NodeRoles was = member;
        was.citizen = was.mayor = kKalTorhum;
        sink.rows[ann.id] = was;
        sink.names[ann.id] = ann.name;
        sink.connect(ann.id);
        assert(NodeMayorService(sink).appoint(ann, &joeva, true).ok);
        assert(sink.node_table.size() == 2);
        assert(sink.node_table[0].first == kKalTorhum && !sink.node_table[0].second.has_value());
        assert(sink.node_table[1].first == kJoeva && sink.node_table[1].second.has_value());
        assert(sink.rows[ann.id].mayor == kJoeva);
        std::cout << "  [ok] the appointee's previous mayor node is cleared first (set_node_mayor(old, nullopt))\n";
    }

    // (c) An offline target: the base row is the stored one, so a stored cooldown and dues survive when the citizen
    // node does not change; nothing is sent because nobody is connected.
    {
        FakeSink sink;
        NodeRoles stored = member;
        stored.citizen = kJoeva;  // already a citizen of the node it becomes mayor of
        sink.rows[bob.id] = stored;
        const auto answer = NodeMayorService(sink).appoint(bob, &joeva);
        assert(answer.ok && answer.lines.size() == 1 && answer.lines[0] == "Bob is now citizen and mayor of Joeva");
        NodeRoles expected = stored;
        expected.mayor = kJoeva;
        assert(sink.rows[bob.id] == expected);  // cooldown, dues, join order, impacts: untouched
        assert(sink.sends.empty());
        assert(sink.reads.size() == 1 && sink.reads[0] == bob.id);  // the database, not a cache, was the base
        assert(sink.node_table.size() == 1 && sink.node_table[0].first == kJoeva);
        std::cout << "  [ok] offline target: stored cooldown/dues survive an unchanged citizen node, nothing sent\n";
    }

    // (d) The displaced mayor, online: its row is read again (mayor 0, still a citizen) and its connection is told.
    {
        FakeSink sink;
        NodeRoles held;
        held.citizen = held.mayor = kJoeva;
        held.cooldown_end = 4242;
        sink.rows["id-old"] = held;
        sink.names["id-old"] = "Old";
        sink.connect("id-old");
        sink.connect(ann.id);
        const auto answer = NodeMayorService(sink).appoint(ann, &joeva);
        assert(answer.ok && answer.lines.size() == 2);
        assert(answer.lines[0] == "Ann is now citizen and mayor of Joeva" && answer.lines[1] == "Old is no longer its mayor");
        assert(sink.rows["id-old"].mayor == 0 && sink.rows["id-old"].citizen == kJoeva);
        assert(sink.rows["id-old"].cooldown_end == 4242);
        const Send to_old{"key-id-old", 0, kJoeva};
        const Send to_ann{"key-id-ann", kJoeva, kJoeva};
        assert(sink.sends.size() == 2 && sink.sends[0] == to_ann && sink.sends[1] == to_old);
        assert(sink.count("read:id-old") == 1 && sink.index_of("save:id-ann") < sink.index_of("read:id-old"));
        // The displaced character is not the one whose node table slot was cleared: the node now names the appointee.
        assert(sink.node_table.size() == 1 && sink.node_table[0].second->character_id == ann.id);
        std::cout << "  [ok] displaced online mayor: row re-read after the save and (0, citizen) sent\n";
    }

    // (d2) The displaced mayor, offline: re-read (so the cache is not stale on its next login), nothing sent for it.
    {
        FakeSink sink;
        NodeRoles held;
        held.citizen = held.mayor = kJoeva;
        sink.rows["id-old"] = held;
        sink.names["id-old"] = "Old";
        sink.connect(ann.id);
        assert(NodeMayorService(sink).appoint(ann, &joeva).ok);
        assert(sink.count("read:id-old") == 1);
        assert(sink.sends.size() == 1 && sink.sends[0].key == "key-id-ann");  // only the appointee is told
        assert(sink.rows["id-old"].mayor == 0);
        std::cout << "  [ok] displaced offline mayor: re-read only, nothing sent\n";
    }

    // (d3) The displaced mayor, online, and its row cannot be read back after the save: the database holds the demotion
    // all the same, so its cache takes mayor 0 (citizen and the rest kept) and its connection is told (0, citizen) --
    // its receive-path mayor gates must not pass on a stale mayor until it logs in again.
    {
        FakeSink sink;
        NodeRoles held;
        held.citizen = held.mayor = kJoeva;
        held.cooldown_end = 4242;
        sink.rows["id-old"] = held;
        sink.cache["id-old"] = held;  // what the character's login cached
        sink.names["id-old"] = "Old";
        sink.connect("id-old");
        sink.connect(ann.id);
        sink.unreadable.insert("id-old");
        const auto answer = NodeMayorService(sink).appoint(ann, &joeva);
        assert(answer.ok && answer.lines.size() == 2);
        assert(sink.rows["id-old"].mayor == 0 && sink.rows["id-old"].citizen == kJoeva);  // the save's demotion
        assert(sink.cache["id-old"].mayor == 0 && sink.cache["id-old"].citizen == kJoeva && sink.cache["id-old"].cooldown_end == 4242);
        const Send to_old{"key-id-old", 0, kJoeva};
        assert(sink.sends.size() == 2 && sink.sends[1] == to_old);
        std::cout << "  [ok] displaced online mayor, row unreadable: cache takes mayor 0 and (0, citizen) is sent\n";
    }

    // (d4) The displaced mayor, offline, and its row cannot be read back: the cache takes mayor 0 all the same
    // (citizen kept), and nothing is sent for it -- only the appointee is told.
    {
        FakeSink sink;
        NodeRoles held;
        held.citizen = held.mayor = kJoeva;
        held.cooldown_end = 4242;
        sink.rows["id-old"] = held;
        sink.cache["id-old"] = held;
        sink.names["id-old"] = "Old";
        sink.connect(ann.id);
        sink.unreadable.insert("id-old");
        assert(NodeMayorService(sink).appoint(ann, &joeva).ok);
        assert(sink.cache["id-old"].mayor == 0 && sink.cache["id-old"].citizen == kJoeva && sink.cache["id-old"].cooldown_end == 4242);
        assert(sink.sends.size() == 1 && sink.sends[0].key == "key-id-ann");
        std::cout << "  [ok] displaced offline mayor, row unreadable: cache takes mayor 0, nothing sent\n";
    }

    // (e) off: {0, 0} sent explicitly although the connection already offered once; the node loses its mayor; the dues
    // start over (the citizen node changes to none) and the cooldown stays.
    {
        FakeSink sink;
        NodeRoles mayor = member;
        mayor.citizen = mayor.mayor = kJoeva;
        sink.rows[ann.id] = mayor;
        sink.names[ann.id] = ann.name;
        sink.connect(ann.id);
        assert(sink.clients[ann.id].node_roles.offered);
        const auto answer = NodeMayorService(sink).appoint(ann, nullptr, true);
        assert(answer.ok && answer.lines.size() == 1 && answer.lines[0] == "No longer a citizen or mayor of any node");
        const Send zeros{"key-id-ann", 0, 0};
        assert(sink.sends.size() == 1 && sink.sends[0] == zeros);
        const auto& row = sink.rows[ann.id];
        assert(row.citizen == 0 && row.mayor == 0 && row.cooldown_end == 5555 && row.dues_due_at == 0 && row.join_order == 0);
        assert(sink.node_table.size() == 1 && sink.node_table[0].first == kJoeva && !sink.node_table[0].second.has_value());
        // A GM's wording names the character.
        const auto gm = NodeMayorService(sink).appoint(ann, nullptr, false);
        assert(gm.ok && gm.lines[0] == "Ann is no longer a citizen or mayor of any node");
        std::cout << "  [ok] off: {0, 0} sent with offered already true, node cleared, cooldown kept\n";
    }

    // (f) Clean failures change nothing at all: no save, no send, no node-table change.
    {
        FakeSink unreadable;
        unreadable.connect(ann.id);
        unreadable.unreadable.insert(ann.id);
        const auto answer = NodeMayorService(unreadable).appoint(ann, &joeva);
        assert(!answer.ok && answer.code == "failed" && unreadable.untouched());

        FakeSink mayors_down;
        mayors_down.rows[ann.id] = member;
        mayors_down.connect(ann.id);
        mayors_down.mayors_throw = true;
        const auto before = mayors_down.rows;
        const auto thrown = NodeMayorService(mayors_down).appoint(ann, &joeva);
        assert(!thrown.ok && thrown.code == "failed" && mayors_down.untouched() && mayors_down.rows == before);

        FakeSink save_down;
        NodeRoles held;
        held.citizen = held.mayor = kJoeva;
        save_down.rows["id-old"] = held;
        save_down.rows[ann.id] = member;
        save_down.connect(ann.id);
        save_down.connect("id-old");
        save_down.save_ok = false;
        const auto stored = save_down.rows;
        const auto refused = NodeMayorService(save_down).appoint(ann, &joeva);
        assert(!refused.ok && refused.code == "failed" && save_down.untouched() && save_down.rows == stored);
        assert(save_down.count("read:id-old") == 0);  // the displaced mayor is not even looked at

        // `off` has no displaced mayor to read, so a store that cannot list mayors does not stop it.
        FakeSink off_while_mayors_down;
        NodeRoles mayor;
        mayor.citizen = mayor.mayor = kJoeva;
        off_while_mayors_down.rows[ann.id] = mayor;
        off_while_mayors_down.mayors_throw = true;
        assert(NodeMayorService(off_while_mayors_down).appoint(ann, nullptr).ok);
        std::cout << "  [ok] unreadable row, throwing mayors(), failing save: refused, nothing saved, sent or set\n";
    }

    // (g) appoint_named: no match, an ambiguous name, one match.
    {
        FakeSink none;
        const auto missing = NodeMayorService(none).appoint_named("Nobody", &joeva);
        assert(!missing.ok && missing.code == "not_found" && none.untouched() && none.reads.empty());

        FakeSink twice;
        twice.lookup.matches = 2;  // the same name in two worlds; `found` is empty then
        const auto ambiguous = NodeMayorService(twice).appoint_named("Ann", &joeva);
        assert(!ambiguous.ok && ambiguous.code == "ambiguous" && twice.untouched() && twice.reads.empty());
        assert(has(ambiguous.lines[0], "\"Ann\""));

        FakeSink one;
        one.lookup.found = ann;
        one.lookup.matches = 1;
        const auto found = NodeMayorService(one).appoint_named("ann", &joeva);
        assert(found.ok);
        assert(one.rows[ann.id].mayor == kJoeva && one.rows[ann.id].citizen == kJoeva);
        std::cout << "  [ok] appoint_named: none -> not_found, two -> ambiguous (nothing read), one -> appointed\n";
    }

    // (h) Appointing the node's current mayor again displaces nobody: no re-read of another character, no extra line.
    {
        FakeSink sink;
        NodeRoles mayor = member;
        mayor.citizen = mayor.mayor = kJoeva;
        sink.rows[ann.id] = mayor;
        sink.names[ann.id] = ann.name;
        sink.connect(ann.id);
        const auto answer = NodeMayorService(sink).appoint(ann, &joeva);
        assert(answer.ok && answer.lines.size() == 1);
        assert(sink.reads.size() == 1 && sink.reads[0] == ann.id);
        assert(sink.rows[ann.id] == mayor);  // the citizen node did not change: the dues stay
        assert(sink.sends.size() == 1);
        assert(sink.node_table.size() == 1 && sink.node_table[0].first == kJoeva && sink.node_table[0].second.has_value());
        std::cout << "  [ok] re-appointing the current mayor: no displaced handling, row unchanged\n";
    }

    // (i) Source pin: the typed commands go through the service and write neither the row nor the node table themselves.
    {
        std::ifstream file(std::string(AOC_REPO_ROOT) + "/src/net/game_server/node_commands.inl", std::ios::binary);
        assert(file.good());
        const std::string source(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
        const auto mayor = handler_body(source, "table.add({\"!mayor\"");
        const auto set_mayor = handler_body(source, "table.add({\"!setmayor\"");
        assert(has(mayor, "node_mayors_.appoint("));
        assert(has(set_mayor, "node_mayors_.appoint_named("));
        for (const auto* body : {&mayor, &set_mayor}) {
            assert(!has(*body, "save_node_roles"));
            assert(!has(*body, "set_mayor("));
            assert(!has(*body, "node_levels_"));
        }
        assert(!has(source, "add_dev_command({\"!setmayor\""));  // registered with table.add: prod needs it
        std::cout << "  [ok] !mayor and !setmayor call node_mayors_ and contain no save_node_roles / set_mayor\n";
    }

    // (j) The vacancy listener (features/elections: an unscheduled election): told when a node loses its mayor without
    // gaining one -- `off`, a mayor moved, vacate, a mayor gone (deleted, renounced) -- and not when an appointment fills
    // or replaces one.
    {
        FakeSink sink;
        NodeMayorService service(sink);
        std::vector<int64_t> told;
        service.set_vacancy_listener([&](int64_t node) { told.push_back(node); });
        assert(service.appoint(ann, &joeva).ok);  // over a vacancy
        assert(told.empty());
        assert(service.appoint(bob, &joeva).ok);  // Ann replaced: Joeva has a mayor
        assert(told.empty());
        assert(service.appoint(bob, &kal).ok);    // Bob moves: Joeva is vacant, Kal Torhum filled
        assert(told == std::vector<int64_t>{kJoeva});
        assert(service.appoint(bob, nullptr).ok); // off
        assert(told == (std::vector<int64_t>{kJoeva, kKalTorhum}));
        // Deleted: no character to tell, the node table cleared, the listener told.
        service.mayor_gone(kThird);
        assert(told.back() == kThird);
        assert(sink.node_table.back().first == kThird && !sink.node_table.back().second);
        service.mayor_gone(0);  // no node: nothing
        assert(told.size() == 3);
        // Renounced: the row is already stored ({0, 0} in the cache); the online character is told that pair.
        sink.cache[ann.id] = NodeRoles{};
        sink.connect(ann.id);
        sink.sends.clear();
        service.mayor_gone(kJoeva, ann.id);
        assert(sink.sends == std::vector<Send>{(Send{"key-" + ann.id, 0, 0})});
        assert(told.back() == kJoeva && sink.saves == 4);  // nothing stored by it
    }
    // (k) vacate: only the mayor column goes -- the citizenship, its dues and its rank stay -- the connection is told
    // (node 0, citizen kept), the node table's Mayor is cleared and the listener told. A node without a mayor, or a
    // database that cannot answer, changes nothing.
    {
        FakeSink sink;
        NodeRoles mayor = member;
        mayor.citizen = mayor.mayor = kKalTorhum;
        sink.rows[ann.id] = mayor;
        sink.names[ann.id] = "Ann";
        sink.connect(ann.id);
        NodeMayorService service(sink);
        std::vector<int64_t> told;
        service.set_vacancy_listener([&](int64_t node) { told.push_back(node); });
        const auto answer = service.vacate(kKalTorhum, "banned");
        assert(answer.ok && answer.lines == std::vector<std::string>{"Ann is no longer its mayor"});
        NodeRoles expected = mayor;
        expected.mayor = 0;
        assert(sink.rows[ann.id] == expected);
        assert(!sink.sends.empty() && sink.sends.back() == (Send{"key-" + ann.id, 0, kKalTorhum}));
        assert(sink.node_table.back().first == kKalTorhum && !sink.node_table.back().second);
        assert(told == std::vector<int64_t>{kKalTorhum});
        assert(sink.index_of("save:" + ann.id) < sink.index_of("node:" + std::to_string(kKalTorhum) + ":-"));

        const auto none = service.vacate(kKalTorhum, "banned");
        assert(!none.ok && none.code == "not_found");
        assert(told.size() == 1);

        FakeSink broken;
        broken.rows[bob.id] = mayor;
        broken.mayors_throw = true;
        NodeMayorService failing(broken);
        assert(!failing.vacate(kKalTorhum, "banned").ok && broken.untouched());
        broken.mayors_throw = false;
        broken.save_ok = false;
        assert(!failing.vacate(kKalTorhum, "banned").ok && broken.untouched());
    }

    std::cout << "test_node_mayor_service: all checks passed\n";
    return 0;
}
