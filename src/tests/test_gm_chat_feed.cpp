// Structured chat stays bounded and private audiences cannot be widened by a filter.
#undef NDEBUG
#include "features/gm_tools/data/chat_feed.h"
#include "protocol/emit/chat_message_codec.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cassert>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace aoc::gm_tools;
using aoc::protocol::emit::ChatCategory;
const std::string alice(32, 'a'), bob(32, 'b'), carol(32, 'c'), other(32, 'd');
const std::string alice_uuid = "AAAAAAAA-AAAA-AAAA-AAAA-AAAAAAAAAAAA";

template<class F> void invalid(F action) {
    bool threw = false;
    try { action(); } catch (const std::invalid_argument&) { threw = true; }
    assert(threw);
}

void expect_ids(const ChatPage& page, std::initializer_list<uint64_t> expected) {
    std::vector<uint64_t> actual;
    for (const auto& message : page.messages) actual.push_back(message.id);
    assert(actual == std::vector<uint64_t>(expected));
}

void channel_and_message_validation() {
    const std::vector<std::pair<std::string, ChatCategory>> channels{
        {"say", ChatCategory::Say}, {"shout", ChatCategory::Shout}, {"global", ChatCategory::Global},
        {"guild", ChatCategory::GuildSay}, {"party", ChatCategory::GroupSay}, {"tell", ChatCategory::Tell}};
    for (const auto& [name, category] : channels) {
        const auto encoded = static_cast<uint8_t>(category);
        assert(send_chat_category(name) == encoded);
        assert(routed_chat_channel(encoded) == name);
    }
    assert(routed_chat_channel(static_cast<uint8_t>(ChatCategory::GroupLeaderSay)) == "party");
    assert(routed_chat_channel(static_cast<uint8_t>(ChatCategory::GroupShout)) == "party");
    assert(!routed_chat_channel(static_cast<uint8_t>(ChatCategory::Status)));
    assert(!routed_chat_channel(static_cast<uint8_t>(ChatCategory::SysBroadcast)));
    assert(!routed_chat_channel(std::numeric_limits<uint8_t>::max()));
    for (const char* name : {"", "announcement", "system", "Say", "global ", "31"}) assert(!send_chat_category(name));

    for (const std::string text : {std::string(), std::string("   "), std::string("!giveitem Sword"),
            std::string("  !announce test"), std::string("!"), std::string("/sit"), std::string(" /rest"),
            std::string("/stand"), std::string("one\ntwo"), std::string("one\rtwo"), std::string("one\ttwo"),
            std::string("one\0two", 7), std::string("one\x7f"), std::string("bad \xff"),
            std::string("\xc0\xaf"), std::string("\xed\xa0\x80"), std::string("\xf4\x90\x80\x80"),
            std::string("\xf0\x9f\x98"), std::string(kChatMessageBytes + 1, 'x')})
        assert(chat_message_error(text));
    for (const std::string text : {std::string("Hello world"), std::string("  Hello  "),
            std::string("Hello; !giveitem stays plain text"), std::string("/hello"),
            std::string("\xf0\x9f\x98\x80"), std::string(kChatMessageBytes, 'x')})
        assert(!chat_message_error(text));
    const std::string emoji = "\xf0\x9f\x98\x80";
    std::string full;
    for (size_t i = 0; i < kChatMessageBytes / emoji.size(); ++i) full += emoji;
    assert(!chat_message_error(full));
    assert(chat_message_error(full + emoji));
}

void accounts_and_audiences() {
    assert(chat_account_id(alice_uuid) == alice);
    assert(same_chat_account(alice_uuid, alice));
    assert(!same_chat_account(alice, bob));
    assert(!same_chat_account("local", "local"));
    assert(!same_chat_account(std::string(32, '0'), std::string(32, '0')));
    for (const std::string account : {std::string(), std::string("local"), alice.substr(1), alice + "a",
            std::string(32, '0'), std::string("00000000-0000-0000-0000-000000000000"),
            std::string("AAAAAAAA_AAAA-AAAA-AAAA-AAAAAAAAAAAA"), std::string(32, 'g'), " " + alice})
        assert(chat_account_id(account).empty());

    ChatFeed feed;
    feed.append("say", alice, "Alice", "Public CASE");
    feed.append("tell", alice, "Alice", "Private tell", {alice_uuid, bob, alice, "invalid"},
                std::chrono::system_clock::time_point{}, "Bob", bob);
    feed.append("guild", bob, "Bob", "Private guild", {bob});
    feed.append("party", carol, "Carol", "Private party", {carol});
    feed.append("announcement", "", "Server", "Welcome");
    expect_ids(feed.read({}), {1, 5});
    ChatQuery query;
    query.account = alice_uuid;
    expect_ids(feed.read(query), {1, 2, 5});
    query.player = "bOB";
    auto targeted = feed.read(query);
    expect_ids(targeted, {2});
    assert(targeted.messages[0].target == "Bob" && targeted.messages[0].target_character_id == bob);
    query.player = bob;
    expect_ids(feed.read(query), {2});
    query.account = other;
    assert(feed.read(query).messages.empty()); // Knowing the private recipient id cannot widen the audience.
    query.player.clear();
    query.account = bob;
    expect_ids(feed.read(query), {1, 2, 3, 5});
    query.account = carol;
    expect_ids(feed.read(query), {1, 4, 5});
    query.account = other;
    expect_ids(feed.read(query), {1, 5});
    query.player = "ALICE";
    expect_ids(feed.read(query), {1});
    query.channel = "tell";
    auto page = feed.read(query);
    assert(page.messages.empty() && page.next == 5);
    query.player = alice;
    assert(feed.read(query).messages.empty());
    query.account = std::string(32, '0');
    assert(feed.read(query).messages.empty());
    query.account = alice.substr(1);
    assert(feed.read(query).messages.empty());
    query.account = alice_uuid;
    expect_ids(feed.read(query), {2});
    query = {};
    query.account = other;
    query.read_private = true; // The API separately requires chat.read and chat.read_private.
    expect_ids(feed.read(query), {1, 2, 3, 4, 5});
    query.channel = "guild";
    expect_ids(feed.read(query), {3});
    query = {};
    query.player = "Ali";
    assert(feed.read(query).messages.empty()); // Player selectors are exact, never prefixes.
    query.player = "ALICE";
    query.text = "case";
    expect_ids(feed.read(query), {1});
    query.player = alice;
    expect_ids(feed.read(query), {1});
}

void bounds_cursors_and_rejected_records() {
    invalid([] { ChatFeed feed(0); });
    invalid([] { ChatFeed feed(kChatFeedMessages + 1); });
    ChatFeed feed(3);
    auto page = feed.read({});
    assert(page.messages.empty() && page.oldest == 1 && page.next == 0 && !page.lost);
    const auto when = std::chrono::system_clock::time_point(std::chrono::milliseconds(1234));
    for (int i = 1; i <= 5; ++i) feed.append("global", alice, "Alice", "Message " + std::to_string(i), {}, when);
    page = feed.read({});
    expect_ids(page, {3, 4, 5});
    assert(page.oldest == 3 && page.next == 5 && !page.lost);
    assert(page.messages.front().time == "1970-01-01T00:00:01.234Z");
    page = feed.read({1, 1});
    expect_ids(page, {3});
    assert(page.lost && page.next == 3);
    expect_ids(feed.read({3, 1}), {4});
    assert(feed.read({5}).messages.empty());
    page = feed.read({std::numeric_limits<uint64_t>::max()});
    assert(page.messages.empty() && page.next == 5);
    feed.append("say", bob, "Bob", "New message");
    expect_ids(feed.read({page.next}), {6});
    ChatQuery query;
    query.limit = 1;
    query.text = "absent";
    page = feed.read(query);
    assert(page.messages.empty() && page.next == 6);
    query.after = page.next;
    feed.append("say", bob, "Bob", "ABSENT found");
    expect_ids(feed.read(query), {7});
    invalid([&] { feed.read({0, 0}); });
    invalid([&] { feed.read({0, kChatPageMessages + 1}); });
    query = {};
    query.channel = "unknown";
    invalid([&] { feed.read(query); });
    query = {};
    query.player = std::string(129, 'x');
    invalid([&] { feed.read(query); });
    query = {};
    query.text = std::string(129, 'x');
    invalid([&] { feed.read(query); });

    ChatFeed refused;
    refused.append("unknown", alice, "Alice", "No");
    refused.append("say", "invalid", "Alice", "No");
    refused.append("say", std::string(32, '0'), "Alice", "No");
    refused.append("say", alice, "", "No");
    refused.append("say", alice, std::string(257, 'x'), "No");
    refused.append("say", alice, "Alice", "  \n\t");
    refused.append("tell", alice, "Alice", "No audience");
    refused.append("guild", alice, "Alice", "Bad audience", {"invalid", std::string(32, '0')});
    assert(refused.read({}).next == 0);
    refused.append("say", alice, "Alice", "Accepted");
    expect_ids(refused.read({}), {1});
}

void utf8_and_control_repair() {
    ChatFeed feed;
    const std::string emoji = "\xf0\x9f\x98\x80";
    std::string over;
    for (size_t i = 0; i <= kGmChatMessageBytes / emoji.size(); ++i) over += emoji;
    feed.append("say", alice, "Alice", over);
    feed.append("say", alice, "Alice", std::string(kGmChatMessageBytes - 1, 'x') + emoji);
    feed.append("say", alice, "Ali\nce", std::string("one\ntwo\tthree\r") + '\x7f');
    feed.append("say", alice, std::string("Ali") + '\xff', std::string("invalid ") + '\xff' + " end");
    feed.append("say", alice, "Alice", std::string(kGmChatMessageBytes, '\xff'));
    const auto page = feed.read({});
    assert(page.messages.size() == 5);
    assert(page.messages[0].text.size() == kGmChatMessageBytes);
    assert(page.messages[1].text == std::string(kGmChatMessageBytes - 1, 'x'));
    assert(page.messages[2].sender == "Ali ce" && page.messages[2].text == "one two three  ");
    assert(page.messages[3].sender == "Ali\xef\xbf\xbd" && page.messages[3].text == "invalid \xef\xbf\xbd end");
    assert(page.messages[4].text.size() == kGmChatMessageBytes - kGmChatMessageBytes % 3);
    for (const auto& message : page.messages) {
        assert(message.text.size() <= kGmChatMessageBytes && message.sender.size() <= 256);
        assert(!chat_message_error(message.text, true));
        for (const auto* text : {&message.text, &message.sender})
            assert(nlohmann::json::parse(nlohmann::json(*text).dump()).get<std::string>() == *text);
    }
}

void concurrent_audiences() {
    ChatFeed feed;
    std::atomic<bool> start{false}, done{false};
    const auto verify = [](const ChatPage& page, const std::string& account) {
        for (const auto& message : page.messages) {
            if (message.channel == "tell") {
                assert(account != other);
                assert(message.character_id == account);
            } else assert(message.channel == "global");
        }
    };
    std::vector<std::thread> readers, writers;
    for (const auto& account : {alice, bob, other}) readers.emplace_back([&, account] {
        while (!start.load()) std::this_thread::yield();
        ChatQuery query;
        query.account = account;
        query.limit = 17;
        do {
            const auto page = feed.read(query);
            uint64_t previous = query.after;
            for (const auto& message : page.messages) { assert(message.id > previous); previous = message.id; }
            assert(page.next >= query.after);
            verify(page, account);
            query.after = page.next;
            std::this_thread::yield();
        } while (!done.load());
    });
    for (const auto& account : {alice, bob}) writers.emplace_back([&, account] {
        while (!start.load()) std::this_thread::yield();
        for (int row = 0; row < 100; ++row) {
            feed.append("tell", account, "Staff", "Private " + std::to_string(row), {account},
                        std::chrono::system_clock::time_point{}, "Self", account);
            feed.append("global", account, "Staff", "Public " + std::to_string(row));
        }
    });
    start = true;
    for (auto& writer : writers) writer.join();
    done = true;
    for (auto& reader : readers) reader.join();
    for (const auto& account : {alice, bob, other}) {
        ChatQuery query;
        query.account = account;
        size_t count = 0;
        for (;;) {
            const auto page = feed.read(query);
            verify(page, account);
            count += page.messages.size();
            if (page.next == query.after) break;
            query.after = page.next;
        }
        assert(count == (account == other ? 200 : 300));
    }
}

void newest_pages_and_conversation_filters() {
    ChatFeed feed;
    for (int i = 0; i < 12; ++i) feed.append("global", alice, "Alice", "Public " + std::to_string(i));
    ChatQuery query;
    query.mode = "tail";
    query.limit = 3;
    auto page = feed.read(query);
    expect_ids(page, {10, 11, 12});
    assert(page.next == 12 && page.first == 10 && page.has_older && !page.has_more);
    const auto feed_id = page.feed_id;
    assert(!feed_id.empty() && ChatFeed{}.read({}).feed_id != feed_id);
    query.mode = "before";
    query.before = page.first;
    page = feed.read(query);
    expect_ids(page, {7, 8, 9});
    assert(page.next == 12 && page.first == 7 && page.has_older);
    query = {};
    query.after = 7;
    query.limit = 2;
    page = feed.read(query);
    expect_ids(page, {8, 9});
    assert(page.has_more && page.next == 9);
    query.after = page.next;
    page = feed.read(query);
    expect_ids(page, {10, 11});
    assert(page.has_more && page.next == 11);
    query.after = page.next;
    page = feed.read(query);
    expect_ids(page, {12});
    assert(!page.has_more && page.next == 12);
    query.after = 9000;
    assert(feed.read(query).reset);

    feed.append("tell", alice, "Alice", "To Bob", {alice, bob}, {}, "Bob", bob, true);
    feed.append("tell", bob, "Bob", "To Alice", {alice, bob}, {}, "Alice", alice);
    feed.append("tell", carol, "Carol", "Private from Carol", {carol, bob}, {}, "Bob", bob);
    query = {};
    query.mode = "tail";
    query.channel = "tell";
    query.account = alice;
    query.player = "bOB";
    query.other = "Alice";
    page = feed.read(query);
    expect_ids(page, {13, 14});
    assert(page.messages.front().gm && !page.messages.back().gm);
    query.direction = "from";
    expect_ids(feed.read(query), {14});
    query.direction = "to";
    expect_ids(feed.read(query), {13});
    query.direction = "any";
    query.other = "Carol";
    assert(feed.read(query).messages.empty()); // A conversation filter cannot reveal another audience.
    query.read_private = true;
    expect_ids(feed.read(query), {15});
    query.other.clear();
    query.account = other;
    query.read_private = false;
    assert(feed.read(query).messages.empty());
    query.mode = "before";
    query.before = 16;
    assert(feed.read(query).messages.empty() && !feed.read(query).has_older);
    query = {};
    query.other = "Bob";
    invalid([&] { feed.read(query); });
    query = {};
    query.mode = "before";
    invalid([&] { feed.read(query); });
    query = {};
    query.direction = "invalid";
    invalid([&] { feed.read(query); });
    query = {};
    query.text = "bad\nfilter";
    invalid([&] { feed.read(query); });

    const auto long_message = std::string(kGmChatMessageBytes, 'x');
    assert(chat_message_error(long_message));
    assert(!chat_message_error(long_message, true));
    assert(chat_message_error(long_message + "x", true));
    feed.append("global", alice, "Alice", long_message, {}, {}, {}, {}, true);
    query = {};
    query.mode = "tail";
    query.limit = 1;
    assert(feed.read(query).messages.front().text == long_message);
}
}

int main() {
    channel_and_message_validation();
    accounts_and_audiences();
    bounds_cursors_and_rejected_records();
    utf8_and_control_repair();
    concurrent_audiences();
    newest_pages_and_conversation_filters();
    std::cout << "GM chat feed: bounds, cursors, audiences, validation and concurrent readers pass\n";
}
