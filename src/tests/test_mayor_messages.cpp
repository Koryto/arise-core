// MayorMessages (features/nodes/net/mayor_messages.h) with a recording sink and no GameServer: an 888 is taken only
// from the node's mayor, checked (control characters, length), held to the cooldown, stored and then kept; the editor's
// own connection is not pushed the summary (it asks again by itself), the node's citizens get the callout; a restart
// keeps the message; a store that cannot answer refuses every edit. The 888 payloads are built with the codec's own FString
// writer, which test_mayor_message_codec proves against the captured 1057 bits.
#undef NDEBUG
#include "features/nodes/net/mayor_messages.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <cassert>
#include <iostream>
#include <stdexcept>

using namespace aoc::net;
using namespace aoc::protocol::emit;
using aoc::world::MayorMessage;

namespace {

constexpr int64_t kKalTorhum = 0x5429e82cbafb002bLL;
constexpr int64_t kJoeva = 0x62d025765679LL;

struct Recorder final : IMayorMessageSink {
    std::map<int64_t, MayorMessage> database;
    bool store_down = false;
    int64_t now = 1770577307;  // frame 3943's creation time, whole seconds
    std::vector<ConnectionRef> connections;
    std::vector<std::pair<std::string, uint32_t>> sent;
    std::vector<std::pair<int64_t, std::string>> changes;
    unsigned saves = 0;

    std::map<int64_t, MayorMessage> load_all() override {
        if (store_down) throw std::runtime_error("the database is down");
        return database;
    }
    void save(int64_t node, const MayorMessage& message) override {
        if (store_down) throw std::runtime_error("the database is down");
        database[node] = message;
        ++saves;
    }
    std::string node_name(int64_t node) override { return node == kKalTorhum ? "Kal Torhum" : node == kJoeva ? "Joeva" : ""; }
    std::vector<ConnectionRef> citizens(int64_t) override { return connections; }
    bool send_controller_rpc(ClientState&, const sockaddr_in&, const std::string& key, uint32_t field,
                             const BunchWriter&) override {
        sent.push_back({key, field});
        return true;
    }
    void message_changed(int64_t node, const std::string& except_key) override { changes.push_back({node, except_key}); }
    int64_t unix_seconds() override { return now; }
};

void send_888(MayorMessages& messages, int64_t mayor_node, const std::string& text) {
    BunchWriter w;
    if (text.empty()) RpcParameterWriter(w).skipped();
    else {
        RpcParameterWriter(w).structure([&](BunchWriter& out) { ChatMessageCodec::write_fstring(out, text); });
    }
    messages.set("mayor", mayor_node, w.data(), w.bit_pos(), 0);
}

}  // namespace

int main() {
    Recorder sink;
    ClientState mayor_cs, citizen_cs, stranger_cs;
    sink.connections = {{"mayor", &mayor_cs}, {"citizen", &citizen_cs}};
    MayorMessages messages(sink);
    assert(!messages.get(kKalTorhum));

    // A mayor's edit: stored with the time, kept, the editor's own client left to ask, the citizens called out.
    send_888(messages, kKalTorhum, "Welcome to Kal Torhum");
    assert(sink.saves == 1 && messages.get(kKalTorhum) && messages.get(kKalTorhum)->text == "Welcome to Kal Torhum");
    assert(messages.get(kKalTorhum)->edited_at == 1770577307 && sink.database.at(kKalTorhum).text == "Welcome to Kal Torhum");
    assert(sink.changes == (std::vector<std::pair<int64_t, std::string>>{{kKalTorhum, "mayor"}}));
    assert(sink.sent.size() == 2 && sink.sent[0] == std::make_pair(std::string("mayor"), CalloutCodec::kCalloutQueueReplicationField) &&
           sink.sent[1].first == "citizen");
    std::cout << "  [ok] a mayor's edit is stored, kept, announced\n";

    // Refusals change nothing: no mayor, a node that is not one, a control character, too long, truncated.
    const auto refused = [&](const std::string& what, auto&& act) {
        const unsigned saves = sink.saves;
        const size_t changes = sink.changes.size(), sent = sink.sent.size();
        act();
        assert(sink.saves == saves && sink.changes.size() == changes && sink.sent.size() == sent && what.size());
    };
    sink.now += 60;
    refused("not a mayor", [&] { send_888(messages, 0, "x"); });
    refused("not a node", [&] { send_888(messages, 0x1234, "x"); });
    refused("control character", [&] { send_888(messages, kKalTorhum, std::string("bad\x01text")); });
    refused("too long", [&] { send_888(messages, kKalTorhum, std::string(1023, 'a') + "bb"); });
    refused("truncated", [&] {
        BunchWriter w;
        RpcParameterWriter(w).structure([&](BunchWriter& out) { ChatMessageCodec::write_fstring(out, "abcdef"); });
        messages.set("mayor", kKalTorhum, w.data(), w.bit_pos() - 1, 0);
    });
    assert(messages.get(kKalTorhum)->text == "Welcome to Kal Torhum");
    std::cout << "  [ok] no mayor, no node, a control character, a long text and a truncated parameter change nothing\n";

    // Line breaks and tabs are input (a multi-line edit box), and anything non-ASCII goes as UTF-16.
    send_888(messages, kKalTorhum, "Line one\r\n\tLine two \xC3\xA4\xE2\x82\xAC");
    assert(messages.get(kKalTorhum)->text == "Line one\r\n\tLine two \xC3\xA4\xE2\x82\xAC");

    // The cooldown: 59 s after the last edit is refused, 60 is taken. Another node's is its own.
    sink.now = 1770577307 + 60;
    const auto edited = messages.get(kKalTorhum)->edited_at;
    assert(edited == 1770577367);  // the edit above, 60 s after the first
    sink.now = edited + 59;
    refused("cooldown", [&] { send_888(messages, kKalTorhum, "too soon"); });
    send_888(messages, kJoeva, "Joeva's own");
    assert(messages.get(kJoeva)->text == "Joeva's own");
    sink.now = edited + 60;
    send_888(messages, kKalTorhum, "");  // the empty message clears the text and keeps the edit time
    assert(messages.get(kKalTorhum)->text.empty() && messages.get(kKalTorhum)->edited_at == edited + 60);
    std::cout << "  [ok] the cooldown is 60 s per node and an empty message clears\n";

    // A restart keeps what was stored; a store that cannot answer refuses every edit and shows nothing.
    {
        MayorMessages restarted(sink);
        assert(restarted.get(kJoeva) && restarted.get(kJoeva)->text == "Joeva's own");
    }
    {
        Recorder down;
        down.store_down = true;
        MayorMessages broken(down);
        down.store_down = false;
        const auto before = down.saves;
        send_888(broken, kKalTorhum, "x");
        assert(down.saves == before && !broken.get(kKalTorhum));
    }
    // A save the store refuses is no edit.
    sink.store_down = true;
    sink.now += 120;
    refused("store down", [&] { send_888(messages, kJoeva, "nope"); });
    assert(messages.get(kJoeva)->text == "Joeva's own" && sink.database.at(kJoeva).text == "Joeva's own");
    std::cout << "  [ok] a restart keeps the message, an unreadable or unwritable store refuses the edit\n";
    std::cout << "test_mayor_messages: ok\n";
}
