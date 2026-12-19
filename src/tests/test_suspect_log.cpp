// The [Suspect] report (features/anticheat/data/suspect.h): client text is escaped to one safe line, every report is counted per kind and handed to
// whoever takes the reports. The line, its limit and the account are the detection module's (modules/anticheat/tests/test_report_log.cpp).
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "features/anticheat/data/suspect.h"

namespace {

using namespace aoc::anticheat;

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_suspect_log: FAILED: " << what << "\n";
    std::exit(1);
}

void test_escape() {
    check(escape_log_text("a\nb\rc\td") == "a\\x0ab\\x0dc\\x09d", "newline, carriage return and tab are escaped");
    check(escape_log_text(std::string("x\x01y\x1fz\x7f", 6)) == "x\\x01y\\x1fz\\x7f", "other control bytes and DEL are escaped");
    check(escape_log_text("a\\b") == "a\\\\b", "a backslash doubles, so an escape cannot be forged");
    check(escape_log_text("a\\x0ab") == "a\\\\x0ab", "a typed \\x0a stays distinguishable from an escaped newline");
    check(escape_log_text("h\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80") == "h\xC3\xA9llo \xE2\x9C\x93 \xF0\x9F\x98\x80", "well-formed UTF-8 is kept");
    check(escape_log_text("a\xFF" "b") == "a\\xffb", "a byte that is not UTF-8 is escaped");
    check(escape_log_text("a\xC3") == "a\\xc3", "a lead byte cut off by the end is escaped");
    check(escape_log_text("a\xC3(") == "a\\xc3(", "a lead byte without its continuation is escaped");
    check(escape_log_text("").empty(), "empty stays empty");
}

void test_cut() {
    const std::string cut = "\xE2\x80\xA6";
    check(escape_log_text("aaaaaaaaaa", 4) == "aaaa" + cut, "a cut after max bytes carries the marker");
    check(escape_log_text("aaaa", 4) == "aaaa", "exactly max bytes is not cut");
    check(escape_log_text("\xC3\xA9\xC3\xA9\xC3\xA9", 3) == "\xC3\xA9" + cut, "a cut never falls inside a UTF-8 sequence");
    check(escape_log_text("a\nb", 2) == "a" + cut, "a cut never falls inside an escape");
    check(escape_log_text(std::string(1000, 'x')).size() == 256 + cut.size(), "the default max is 256");
}

void test_kinds() {
    check(kKindCount == 13 && g_suspect_events.size() == 13, "thirteen kinds");
    const char* const names[] = {"malformed", "flood", "reach", "foliage_state", "ability", "revive", "skill", "movement", "unknown_instance", "combo", "sale", "player_trade", "device"};
    for (size_t i = 0; i < kKindCount; ++i)
        check(std::string(kind_name(static_cast<Kind>(i))) == names[i], std::string("kind name ") + names[i]);
}

void test_counter() {
    for (auto& counter : g_suspect_events) counter.store(0);
    for (int i = 0; i < 30; ++i) report(Kind::malformed, "10.0.0.1:1000", "line\nbreak");
    report(Kind::malformed, "Some Name", "x", "0123456789abcdef0123456789abcdef");
    check(g_suspect_events[static_cast<size_t>(Kind::malformed)].load() == 31, "every report counts, with no one taking it");
    check(g_suspect_events[static_cast<size_t>(Kind::flood)].load() == 0, "another kind is untouched");
}

// Who takes the reports (suspect.h g_suspect_sink; the detection module's, module.h `start_reports`): handed every report once, with the text as the caller gave it; no
// account for a report made under `who`'s binding, the given one -- unchecked -- otherwise; `summary` only when the caller says so; nothing without a taker.
struct Told {
    Kind kind;
    std::string who, detail, account;
    bool bound, summary;
};
std::vector<Told>& told() {
    static std::vector<Told> all;
    return all;
}
void collect(Kind kind, std::string_view who, std::string_view detail, const std::string_view* account, bool summary) {
    told().push_back({kind, std::string(who), std::string(detail), account ? std::string(*account) : std::string(), !account, summary});
}

void test_sink() {
    const std::string acct = "0123456789abcdef0123456789abcdef";
    report(Kind::flood, "k", "no taker, nobody told");
    check(told().empty(), "without a taker nothing is told");
    g_suspect_sink.store(&collect);
    const auto before = g_suspect_events[static_cast<size_t>(Kind::skill)].load();
    for (int i = 0; i < 30; ++i) report(Kind::skill, "w", "x", acct);
    check(told().size() == 30 && g_suspect_events[static_cast<size_t>(Kind::skill)].load() == before + 30, "every report is counted and handed over");
    check(told()[0].kind == Kind::skill && told()[0].who == "w" && told()[0].detail == "x" && told()[0].account == acct && !told()[0].bound && !told()[0].summary,
          "the kind, who, detail, the given account, no summary");
    told().clear();
    report(Kind::malformed, "a\nb", "line\nbreak", "garbage");
    check(told().size() == 1 && told()[0].who == "a\nb" && told()[0].detail == "line\nbreak" && told()[0].account == "garbage",
          "text and account are handed over as the caller gave them (the taker escapes and checks)");
    told().clear();
    report(Kind::movement, "n", "more findings", acct, true);
    check(told().size() == 1 && told()[0].summary, "a summary says so");
    told().clear();
    report(Kind::reach, "conn", "far");
    check(told().size() == 1 && told()[0].bound && !told()[0].summary, "a report under who's binding names no account");
    told().clear();
    report(Kind::malformed, "w", std::string(1000, 'z'));
    check(told().size() == 1 && told()[0].detail.size() == 1000, "a long detail is handed over whole: nothing is copied on the calling thread");
    g_suspect_sink.store(nullptr);
    told().clear();
    report(Kind::flood, "k", "after");
    check(told().empty(), "a cleared taker is told nothing");
}

}  // namespace

int main() {
    test_escape();
    test_cut();
    test_kinds();
    test_counter();
    test_sink();
    std::cout << "test_suspect_log: ok\n";
    return 0;
}
