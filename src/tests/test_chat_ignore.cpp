#undef NDEBUG
#include "features/chat_ignore/net/chat_ignore.h"
#include "features/chat_ignore/wire/chat_ignore_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::chat_ignore::ChatIgnore;
using aoc::chat_ignore::IChatIgnoreSink;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ChatMessageCodec;
using aoc::protocol::emit::RpcParameterWriter;
using namespace std::chrono_literals;

namespace {

// Captured controller690/776 parameter payloads, both73bits: Elta.
// aoc_tank_everything_20260203_211909.pcap frames29673/29977, SHA256
// e4a040e685a8959b807bc68c0f4e3f4b9b70ae5b653a186f5ce8a0612972220c;
// docs/chat-ignore.md records source and bit-exact reply/list evidence.
constexpr std::array<uint8_t, 10> kName = {0x0b,0x00,0x00,0x00,0x8a,0xd8,0xe8,0xc2,0x00,0x00};
const auto kNow = ChatIgnore::Clock::time_point{} + 100s;

std::string folded(std::string value) {
    for (char& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return value;
}

struct List {
    std::string key;
    std::vector<std::string> names;
};
struct Reply {
    std::string key;
    bool ignored;
    std::string name;
};

// Durable state outlives the service and connection. Failure controls distinguish
// a rolled-back write from COMMIT succeeding before the caller loses its result.
struct Sink final : IChatIgnoreSink {
    std::map<std::string, std::string> seated;
    std::map<std::string, std::vector<std::string>> durable;
    std::vector<List> lists;
    std::vector<Reply> replies;
    std::vector<std::string> events;
    size_t character_calls = 0, loads = 0, stores = 0, list_attempts = 0, response_attempts = 0;
    unsigned fail_load = 0, fail_store = 0, fail_list = 0, fail_response = 0;
    bool fail_after_commit = false;

    std::optional<std::string> character(const std::string& key) override {
        ++character_calls;
        const auto found = seated.find(key);
        return found == seated.end() ? std::nullopt : std::optional<std::string>{found->second};
    }
    std::vector<std::string> load(const std::string& character_id) override {
        ++loads;
        events.push_back("load:" + character_id);
        if (fail_load) { --fail_load; throw std::runtime_error("read unavailable"); }
        return durable[character_id];
    }
    std::vector<std::string> set_ignored(const std::string& character_id, const std::string& name, bool ignored) override {
        ++stores;
        events.push_back("store:" + character_id);
        if (fail_store) { --fail_store; throw std::runtime_error("transaction rolled back"); }
        auto& names = durable[character_id];
        const auto found = std::find_if(names.begin(), names.end(), [&](const std::string& existing) {
            return folded(existing) == folded(name);
        });
        if (ignored && found == names.end()) names.push_back(name);
        if (!ignored && found != names.end()) names.erase(found);
        events.push_back("commit:" + character_id);
        if (fail_after_commit) {
            fail_after_commit = false;
            throw std::runtime_error("COMMIT reply lost");
        }
        return names;
    }
    bool send_list(const std::string& key, const std::vector<std::string>& names) override {
        ++list_attempts;
        if (fail_list) { --fail_list; events.push_back("list-failed:" + key); return false; }
        lists.push_back({key, names});
        events.push_back("list:" + key);
        return true;
    }
    bool send_response(const std::string& key, bool ignored, const std::string& name) override {
        ++response_attempts;
        if (fail_response) { --fail_response; events.push_back("response-failed:" + key); return false; }
        replies.push_back({key, ignored, name});
        events.push_back("response:" + key);
        return true;
    }
};

bool captured_rpc(ChatIgnore& service, uint32_t field, ChatIgnore::Clock::time_point now = kNow,
                  const std::string& key = "one") {
    return service.on_rpc(key, field, kName.data(), kName.size(), 0, 73, now);
}

BunchWriter name_parameter(const std::string& name) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& value) { ChatMessageCodec::write_fstring(value, name); });
    return out;
}

bool named_rpc(ChatIgnore& service, uint32_t field, const std::string& name,
               ChatIgnore::Clock::time_point now = kNow, const std::string& key = "one") {
    const auto wire = name_parameter(name);
    return service.on_rpc(key, field, wire.data(), wire.byte_size(), 0, wire.bit_pos(), now);
}

void ordered(const Sink& sink, const std::string& first, const std::string& second) {
    const auto a = std::find(sink.events.begin(), sink.events.end(), first);
    const auto b = std::find(sink.events.begin(), sink.events.end(), second);
    assert(a != sink.events.end() && b != sink.events.end() && a < b);
}

void captured_mutations_publish_after_commit() {
    Sink sink;
    sink.seated["one"] = "character-a";
    sink.durable["character-a"] = {"Existing"};
    ChatIgnore service(sink);
    service.tick("one", kNow);
    assert(sink.lists.size() == 1 && sink.lists.back().names == std::vector<std::string>{"Existing"});
    sink.events.clear();
    assert(captured_rpc(service, 690));
    assert((sink.durable["character-a"] == std::vector<std::string>{"Existing", "Elta"}));
    assert(sink.lists.back().names == sink.durable["character-a"]);
    assert(sink.replies.size() == 1 && sink.replies.back().ignored && sink.replies.back().name == "Elta");
    ordered(sink, "commit:character-a", "list:one");
    ordered(sink, "list:one", "response:one");
    sink.events.clear();
    assert(captured_rpc(service, 776, kNow + 1s));
    assert(sink.durable["character-a"] == std::vector<std::string>{"Existing"});
    assert(sink.lists.back().names == sink.durable["character-a"]);
    assert(sink.replies.size() == 2 && !sink.replies.back().ignored && sink.replies.back().name == "Elta");
    ordered(sink, "commit:character-a", "list:one");
    ordered(sink, "list:one", "response:one");
}

void duplicates_isolation_and_restore() {
    Sink sink;
    sink.seated = {{"one", "character-a"}, {"two", "character-b"}};
    sink.durable["character-b"] = {"Other"};
    ChatIgnore service(sink);
    assert(captured_rpc(service, 690));
    const auto replies = sink.replies.size(), lists = sink.lists.size();
    assert(named_rpc(service, 690, "eLTA"));
    assert(sink.replies.size() == replies && sink.lists.size() == lists);
    assert(sink.durable["character-a"] == std::vector<std::string>{"Elta"});
    assert(captured_rpc(service, 776));
    const auto removed_replies = sink.replies.size(), removed_lists = sink.lists.size();
    assert(captured_rpc(service, 776));
    assert(sink.replies.size() == removed_replies && sink.lists.size() == removed_lists);
    assert(sink.durable["character-a"].empty());
    service.tick("two", kNow);
    assert(sink.lists.back().key == "two" && sink.lists.back().names == std::vector<std::string>{"Other"});

    // A new character view reloads durable state. Re-exporting that same view
    // resends its cached names, without inventing a modern list-request RPC.
    sink.durable["character-a"] = {"OfflineName"};
    service.forget("one");
    service.tick("one", kNow + 1s);
    assert(sink.lists.back().key == "one" && sink.lists.back().names == std::vector<std::string>{"OfflineName"});
    const auto delivered = sink.lists.size(), loaded = sink.loads;
    service.reset_delivery("one");
    service.tick("one", kNow + 2s);
    assert(sink.lists.size() == delivered + 1 && sink.loads == loaded);
    assert(sink.lists.back().names == std::vector<std::string>{"OfflineName"});
    assert(sink.durable["character-b"] == std::vector<std::string>{"Other"});

    service.forget("one");
    sink.seated.erase("one");
    sink.seated["reconnected"] = "character-a";
    service.tick("reconnected", kNow + 10s);
    assert(sink.lists.back().key == "reconnected" && sink.lists.back().names == sink.durable["character-a"]);
    const auto stable_replies = sink.replies.size();
    ChatIgnore restarted(sink);
    restarted.tick("reconnected", kNow + 20s);
    assert(sink.lists.back().names == sink.durable["character-a"] && sink.replies.size() == stable_replies);
    const auto sent = sink.lists.size();
    restarted.reset_delivery("reconnected");
    restarted.tick("reconnected", kNow + 21s);
    assert(sink.lists.size() == sent + 1 && sink.lists.back().names == sink.durable["character-a"]);
}

void failed_list_and_response_delivery_retry() {
    Sink sink;
    sink.seated["one"] = "character-a";
    ChatIgnore service(sink);
    service.tick("one", kNow);
    sink.fail_list = 1;
    assert(captured_rpc(service, 690));
    assert(sink.durable["character-a"] == std::vector<std::string>{"Elta"});
    assert(sink.lists.back().names.empty() && sink.replies.empty());
    const auto writes = sink.stores;
    service.tick("one", kNow + 1s);
    assert(sink.stores == writes && sink.lists.back().names == sink.durable["character-a"]);
    assert(sink.replies.size() == 1 && sink.replies.back().ignored);

    sink.fail_response = 1;
    const auto old_replies = sink.replies.size();
    assert(captured_rpc(service, 776));
    assert(sink.durable["character-a"].empty() && sink.lists.back().names.empty());
    assert(sink.replies.size() == old_replies);
    const auto delivered_lists = sink.lists.size(), stored = sink.stores;
    service.tick("one", kNow + 2s);
    assert(sink.stores == stored && sink.lists.size() == delivered_lists);
    assert(sink.replies.size() == old_replies + 1 && !sink.replies.back().ignored);
    service.tick("one", kNow + 3s);
    assert(sink.replies.size() == old_replies + 1 && sink.lists.size() == delivered_lists);
}

void failed_load_preserves_last_published_list() {
    Sink sink;
    sink.seated["one"] = "character-a";
    sink.durable["character-a"] = {"Known"};
    sink.fail_load = 1;
    ChatIgnore service(sink);
    service.tick("one", kNow);
    assert(sink.loads == 1 && sink.lists.empty());
    service.tick("one", kNow + 4s);
    assert(sink.loads == 1 && sink.lists.empty());
    service.tick("one", kNow + 5s);
    assert(sink.loads == 2 && sink.lists.size() == 1 && sink.lists.back().names == std::vector<std::string>{"Known"});
    const auto delivered = sink.lists.size();
    sink.fail_store = 1;
    assert(captured_rpc(service, 690, kNow + 6s));
    assert(sink.lists.size() == delivered && sink.lists.back().names == std::vector<std::string>{"Known"});
    service.tick("one", kNow + 10s);
    assert(sink.lists.size() == delivered);
    sink.fail_load = 1;
    service.tick("one", kNow + 11s);
    assert(sink.lists.size() == delivered && sink.lists.back().names == std::vector<std::string>{"Known"});
    sink.durable["character-a"] = {"Known", "DurableChange"};
    service.tick("one", kNow + 15s);
    assert(sink.lists.size() == delivered);
    service.tick("one", kNow + 16s);
    assert(sink.lists.size() == delivered + 1 && sink.lists.back().names == sink.durable["character-a"]);
    assert(sink.replies.empty());
}

void failed_notifications_coalesce_to_the_latest_committed_action() {
    Sink sink;
    sink.seated["one"] = "character-a";
    ChatIgnore service(sink);
    service.tick("one", kNow);
    sink.fail_response = 3;
    assert(captured_rpc(service, 690));
    assert(captured_rpc(service, 776, kNow + 1s));
    assert(captured_rpc(service, 690, kNow + 2s));
    assert(sink.replies.empty());
    assert(sink.durable["character-a"] == std::vector<std::string>{"Elta"});
    const auto writes = sink.stores, lists = sink.lists.size();
    service.tick("one", kNow + 3s);
    assert(sink.stores == writes && sink.lists.size() == lists);
    assert(sink.replies.size() == 1 && sink.replies.back().ignored && sink.replies.back().name == "Elta");
    service.tick("one", kNow + 4s);
    assert(sink.replies.size() == 1);
}

void failed_store_and_uncertain_commit_require_readback() {
    Sink sink;
    sink.seated["one"] = "character-a";
    sink.durable["character-a"] = {"Known"};
    ChatIgnore service(sink);
    service.tick("one", kNow);
    const auto sent = sink.lists.size();
    sink.fail_store = 1;
    assert(captured_rpc(service, 690));
    assert(sink.durable["character-a"] == std::vector<std::string>{"Known"});
    assert(sink.lists.size() == sent && sink.replies.empty());
    const auto loads = sink.loads;
    service.tick("one", kNow + 4s);
    assert(sink.loads == loads && sink.lists.size() == sent);
    service.tick("one", kNow + 5s);
    assert(sink.loads == loads + 1 && sink.replies.empty());
    for (const auto& list : sink.lists) assert(list.names == std::vector<std::string>{"Known"});

    sink.fail_after_commit = true;
    assert(captured_rpc(service, 690, kNow + 6s));
    assert((sink.durable["character-a"] == std::vector<std::string>{"Known", "Elta"}));
    assert(sink.lists.size() == sent && sink.replies.empty());
    service.tick("one", kNow + 10s);
    assert(sink.lists.size() == sent && sink.replies.empty());
    service.tick("one", kNow + 11s);
    assert(sink.lists.size() == sent + 1 && sink.lists.back().names == sink.durable["character-a"]);
    assert(sink.replies.empty());  // no invented success/error ACK for the doubtful write
    const auto writes = sink.stores;
    service.tick("one", kNow + 12s);
    assert(sink.stores == writes && sink.lists.size() == sent + 1 && sink.replies.empty());
}

void character_switch_retires_old_notifications() {
    Sink sink;
    sink.seated["one"] = "character-a";
    sink.durable["character-b"] = {"BOnly"};
    ChatIgnore service(sink);
    service.tick("one", kNow);
    sink.fail_response = 1;
    assert(captured_rpc(service, 690));
    assert(sink.replies.empty() && sink.durable["character-a"] == std::vector<std::string>{"Elta"});
    sink.seated["one"] = "character-b";
    service.tick("one", kNow + 1s);
    assert(sink.lists.back().names == std::vector<std::string>{"BOnly"} && sink.replies.empty());
    service.tick("one", kNow + 2s);
    assert(sink.replies.empty());
    sink.seated["one"] = "character-a";
    service.tick("one", kNow + 3s);
    assert(sink.lists.back().names == std::vector<std::string>{"Elta"} && sink.replies.empty());
}

void malformed_requests_and_server_name_budget_have_no_effects() {
    Sink sink;
    sink.seated["one"] = "character-a";
    ChatIgnore service(sink);
    assert(!service.on_rpc("one", 689, kName.data(), kName.size(), 0, 73, kNow));
    for (size_t bits = 0; bits < 73; ++bits)
        assert(service.on_rpc("one", 690, kName.data(), kName.size(), 0, bits, kNow));
    assert(service.on_rpc("one", 776, kName.data(), 1, 0, 73, kNow));
    assert(!service.on_rpc("one", 692, kName.data(), kName.size(), 0, 1, kNow));
    const std::array<uint8_t, 1> absent{0};
    assert(service.on_rpc("one", 690, absent.data(), absent.size(), 0, 1, kNow));
    for (const auto& rejected : std::vector<std::string>{"", "A\nB", "A\x7f", std::string("A\0B", 3), std::string(129, 'A')})
        assert(named_rpc(service, 690, rejected));
    assert(sink.character_calls == 0 && sink.loads == 0 && sink.stores == 0 && sink.list_attempts == 0 && sink.response_attempts == 0);

    // This is the documented server byte budget, not a claimed retail limit.
    assert(named_rpc(service, 690, std::string(128, 'A')));
    assert(sink.stores == 1 && sink.replies.size() == 1);
    sink.seated.erase("one");
    const auto stored = sink.stores, delivered = sink.lists.size();
    assert(captured_rpc(service, 690));
    service.tick("one", kNow + 1s);
    assert(sink.stores == stored && sink.lists.size() == delivered);
}

}  // namespace

int main() {
    captured_mutations_publish_after_commit();
    duplicates_isolation_and_restore();
    failed_list_and_response_delivery_retry();
    failed_load_preserves_last_published_list();
    failed_notifications_coalesce_to_the_latest_committed_action();
    failed_store_and_uncertain_commit_require_readback();
    character_switch_retires_old_notifications();
    malformed_requests_and_server_name_budget_have_no_effects();
    std::cout << "test_chat_ignore: captured RPCs, durable projection, isolation and failure retries pass\n";
}
