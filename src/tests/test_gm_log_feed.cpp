// The live GM log stream: bounded UTF-8 rows, no private endpoints or auth
// data, cursor loss and filtering, and concurrent log writers/readers.
#undef NDEBUG
#include "features/gm_tools/data/log_feed.h"

#include <spdlog/details/log_msg.h>
#include <spdlog/logger.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cassert>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
using aoc::gm_tools::LogFeed;
using aoc::gm_tools::LogQuery;

void write(LogFeed& feed, const std::string& text, spdlog::level::level_enum level = spdlog::level::info) {
    spdlog::details::log_msg message(spdlog::source_loc{}, "gm-feed-test", level, spdlog::string_view_t(text.data(), text.size()));
    message.time = spdlog::log_clock::time_point(std::chrono::milliseconds(1234));
    feed.log(message);
}

template <class F> void invalid(F action) {
    bool threw = false;
    try { action(); } catch (const std::invalid_argument&) { threw = true; }
    assert(threw);
}
}

int main() {
    invalid([] { LogFeed feed(0); });
    invalid([] { LogFeed feed(1001); });
    invalid([] { LogFeed feed(10, 3); });
    invalid([] { LogFeed feed(10, 2049); });

    LogFeed feed(3);
    auto page = feed.read({});
    assert(page.lines.empty() && page.oldest == 1 && page.next == 0 && !page.lost);
    for (int i = 1; i <= 5; ++i) write(feed, "[Combat] line " + std::to_string(i));
    page = feed.read({});
    assert(page.lines.size() == 3 && page.oldest == 3 && page.next == 5 && !page.lost);
    assert(page.lines.front().id == 3 && page.lines.back().id == 5);
    assert(page.lines.front().time == "1970-01-01T00:00:01.234Z" && page.lines.front().level == "info");
    page = feed.read({1, 1});
    assert(page.lost && page.oldest == 3 && page.next == 3 && page.lines.size() == 1);
    page = feed.read({3, 1});
    assert(!page.lost && page.next == 4 && page.lines.front().id == 4);
    page = feed.read({5});
    assert(page.lines.empty() && page.next == 5 && !page.lost);
    page = feed.read({100000});
    assert(page.lines.empty() && page.next == 5);  // a future cursor cannot hide all future messages

    LogFeed filtered;
    write(filtered, "[Combat] debug line", spdlog::level::debug);
    write(filtered, "[Combat] failed to land", spdlog::level::warn);
    write(filtered, "[Inventory] failed to equip", spdlog::level::err);
    write(filtered, "[COMBAT] failed to revive", spdlog::level::critical);
    write(filtered, "[CombatLoop] failed test", spdlog::level::warn);
    write(filtered, "[Combat] normal line");
    page = filtered.read({0, 1, "warn", "combat", "FAILED"});
    assert(page.lines.size() == 1 && page.lines[0].id == 2 && page.next == 2 && page.lines[0].level == "warn");
    assert(filtered.read({0, 1, "warning", "combat", "FAILED"}).lines[0].id == 2);
    page = filtered.read({page.next, 100, "warn", "[Combat]", "failed"});
    assert(page.lines.size() == 1 && page.lines[0].id == 4 && page.next == 6);
    page = filtered.read({page.next, 100, "warn", "Combat", "failed"});
    assert(page.lines.empty() && page.next == 6);
    page = filtered.read({0, 100, "error"});
    assert(page.lines.size() == 2 && page.lines[0].id == 3 && page.lines[1].id == 4);
    invalid([&] { filtered.read({0, 0}); });
    invalid([&] { filtered.read({0, 101}); });
    invalid([&] { filtered.read({0, 100, "bad"}); });
    invalid([&] { filtered.read({0, 100, "", std::string(65, 'x')}); });
    invalid([&] { filtered.read({0, 100, "", "", std::string(129, 'x')}); });

    LogFeed privacy;
    write(privacy, "[Combat] 127.0.0.1:7229 -> 192.0.2.71, [::1]:443 and fe80::f123%eth0 mail gm@example.com");
    for (const char* value : {"account id=abc", "session revoked", "token abc", "password bad", "secret value", "Authorization: Bearer value",
                               "cookie header", "postgresql://user:pass@host/db", "AOC_DATABASE_URL=userpass", "[Console] server.logs by console"})
        write(privacy, value);
    page = privacy.read({});
    assert(page.lines.size() == 1 && page.next == 1);
    assert(page.lines[0].text == "[Combat] [ip] -> [ip], [[ip]]:443 and [ip] mail [email]");
    for (const char* value : {"[Chat] player cat 45 -> Recipient: private text", "[chat] public text",
                             "[Console] chat.send {\"text\":\"private text\"} by staff",
                             "[DevApi] write chat.send {\"text\":\"private text\"} -> ok",
                             "[GM] Live dev API: staff op chat.send on avatar -> ok",
                             "[Console] chat.list {\"text\":\"private search\"} by staff"}) write(privacy, value);
    assert(privacy.read({}).lines.size() == 1);

    // Real live Console/GM audits contain the validated operator label; this must not hide the action itself.
    LogFeed audits;
    const std::string compact = "10000000000000000000000000000001";
    const std::string canonical = "10000000-0000-0000-0000-000000000001";
    const std::vector<std::string> visible{
        "[Console] server.announce {\"text\":\"Hosted GM runtime smoke\"} by live gm_smoke (admin, account " + compact + ")",
        "[GM] Live dev API: gm_smoke (gm, account " + canonical + ") op server.announce on world -> ok",
        "[GM] live gm_smoke (viewer, account ABCDEF00000000000000000000000001) inspected creature state",
        "[GM] gm_smoke (gm, account " + compact + ") met other_gm (admin, account " + canonical + ")"};
    for (const auto& line : visible) write(audits, line);
    const std::vector<std::string> invalid_labels{"(admin, account " + compact.substr(1) + ")", "(admin, account " + compact + "0)",
                             "(admin, account 10000000_0000-0000-0000-000000000001)",
                             "(gm, account 10000000-0000-0000-0000-00000000000z)",
                             "(gm, account " + compact, "(developer, account " + compact + ")",
                             "(admin,account " + compact + ")", "(admin, ACCOUNT " + compact + ")"};
    for (const auto& label : invalid_labels)
        write(audits, "[Console] server.announce by live gm_smoke " + label);
    const auto valid_label = " (admin, account " + compact + ")";
    for (const char* extra : {" account status changed", " session ended", " token abc", " password bad", " secret value",
                              " Authorization value", " Bearer value", " cookie header", " server.logs", " ACCOUNT username=private"})
        write(audits, "[GM] audit" + valid_label + extra);
    write(audits, "[Auth] account signed in");
    write(audits, "[Console] account username changed" + valid_label);
    page = audits.read({});
    assert(page.lines.size() == visible.size() && page.next == visible.size());
    for (size_t row = 0; row < visible.size(); ++row) assert(page.lines[row].text == visible[row]);
    page = audits.read({0, 100, "", "", "Hosted GM runtime smoke"});
    assert(page.lines.size() == 1 && page.lines[0].text == visible[0]);

    LogFeed utf8(3, 15);
    const std::string emoji = "\xf0\x9f\x98\x80";
    write(utf8, emoji + emoji + emoji + emoji);
    write(utf8, "one\ntwo\tthree");
    write(utf8, "invalid \xff end");
    page = utf8.read({});
    assert(page.lines[0].text == emoji + emoji + emoji && page.lines[0].text.size() == 12);
    assert(page.lines[1].text == "one two three");
    assert(page.lines[2].text == "invalid \xef\xbf\xbd end");
    for (const auto& line : page.lines) {
        assert(line.text.size() <= 15);
        assert(nlohmann::json::parse(nlohmann::json(line.text).dump()).get<std::string>() == line.text);
    }

    auto concurrent = std::make_shared<LogFeed>();
    spdlog::logger logger("concurrent-gm-feed", concurrent);
    std::atomic<bool> done{false};
    std::thread reader([&] {
        uint64_t cursor = 0;
        while (!done.load()) {
            const auto current = concurrent->read({cursor, 20});
            uint64_t previous = cursor;
            for (const auto& line : current.lines) { assert(line.id > previous); previous = line.id; }
            assert(current.next >= cursor);
            cursor = current.next;
            std::this_thread::yield();
        }
    });
    std::vector<std::thread> writers;
    for (int worker = 0; worker < 4; ++worker)
        writers.emplace_back([&, worker] { for (int row = 0; row < 500; ++row) logger.info("[Combat] worker {} row {}", worker, row); });
    for (auto& writer : writers) writer.join();
    done = true;
    reader.join();
    page = concurrent->read({1});
    assert(page.lost && page.oldest == 1001 && page.lines.size() == 100);
    assert(page.lines.front().id == 1001 && page.lines.back().id == 1100 && page.next == 1100);
    std::vector<uint64_t> seen;
    uint64_t cursor = 0;
    for (;;) {
        const auto current = concurrent->read({cursor});
        for (const auto& line : current.lines) seen.push_back(line.id);
        if (current.next == cursor) break;
        cursor = current.next;
    }
    assert(seen.size() == 1000 && seen.front() == 1001 && seen.back() == 2000);
    for (size_t row = 1; row < seen.size(); ++row) assert(seen[row] == seen[row - 1] + 1);
}
