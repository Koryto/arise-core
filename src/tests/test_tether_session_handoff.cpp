// tether_server --session-stdin: the launcher hands the tether ONE JSON line {"game_token","username"} on stdin and
// open_session answers with that game token instead of the fixed emulator tokens (PLAN.md 4.1, launcher-accounts).
// Covers the line parser, the bounded reader (EOF, over-long lines, CRLF), which tokens open_session picks in both modes,
// and that the debug tag dump never prints a token. The stdin thread and the EOF exit live in tether_server_main.cpp.
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <sstream>
#include <string>

#include "services/tether/tether_service.h"

int main() {
    // ── parse_session_line ────────────────────────────────────────────────────
    const auto ok = tether::parse_session_line(R"({"game_token":"a.b.c","username":"Aria"})");
    assert(ok && ok->game_token == "a.b.c" && ok->username == "Aria");
    assert(tether::parse_session_line(R"( {"username":"Aria","game_token":"t","extra":1} )"));  // order, spaces, extras
    assert(!tether::parse_session_line(""));
    assert(!tether::parse_session_line("not json"));
    assert(!tether::parse_session_line("[1,2]"));
    assert(!tether::parse_session_line(R"({"game_token":"t"})"));                  // missing username
    assert(!tether::parse_session_line(R"({"username":"u"})"));                    // missing token
    assert(!tether::parse_session_line(R"({"game_token":"","username":"u"})"));    // empty token
    assert(!tether::parse_session_line(R"({"game_token":5,"username":"u"})"));     // wrong type
    assert(!tether::parse_session_line(R"({"game_token":"t","username":null})"));
    assert(!tether::parse_session_line(R"({"game_token":"t","username":"u")"));     // truncated

    // ── read_bounded_line ─────────────────────────────────────────────────────
    {
        std::istringstream in("one\r\ntwo\n" + std::string(20, 'x') + "\nthree");
        std::string line;
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::line && line == "one");   // CRLF
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::line && line == "two");
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::too_long && line.empty());
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::line && line == "three");  // unterminated tail
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::eof);
    }
    {
        // exactly max bytes is fine, max + 1 is not; an over-long unterminated tail is too_long, not a truncated session
        std::istringstream in(std::string(10, 'a') + "\n" + std::string(11, 'b') + "\n" + std::string(11, 'c'));
        std::string line;
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::line && line.size() == 10);
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::too_long);
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::too_long);
        assert(tether::read_bounded_line(in, line, 10) == tether::LineStatus::eof);
    }
    {   // garbage, then a valid line: the later valid line is what a reader loop ends up with
        std::istringstream in("garbage\n{\"game_token\":\"t1\",\"username\":\"u\"}\n{\"game_token\":\"t2\",\"username\":\"u\"}\n");
        std::string line;
        std::optional<tether::GameSession> current;
        while (tether::read_bounded_line(in, line) != tether::LineStatus::eof)
            if (auto s = tether::parse_session_line(line)) current = std::move(s);
        assert(current && current->game_token == "t2");
    }

    // ── open_session_tokens: both modes ───────────────────────────────────────
    const auto fixed = tether::open_session_tokens(false, nullptr);   // dev runtime, no flag: today's fixed tokens
    assert(fixed && fixed->auth_token == "emulator-ics-token-deadbeef" && fixed->refresh_token == "emulator-refresh-deadbeef"
           && fixed->auth0_accesstoken == "emulator-auth0-deadbeef");
    const tether::GameSession session{"hdr.pay.sig", "Aria"};
    assert(open_session_tokens(false, &session)->auth_token == "emulator-ics-token-deadbeef");  // a session is ignored without the flag

    assert(!tether::open_session_tokens(true, nullptr));              // flag, no session yet: caller replies result=error
    const auto managed = tether::open_session_tokens(true, &session);
    assert(managed && managed->auth_token == "hdr.pay.sig");
    assert(managed->refresh_token == "launcher-managed" && managed->auth0_accesstoken == "launcher-managed");

    // ── the debug dump hides tokens ───────────────────────────────────────────
    for (const char* key : {"auth_token", "refresh_token", "auth0_accesstoken"}) {
        const std::string shown = tether::loggable_tag_value(key, "hdr.pay.sig");
        assert(shown.find("hdr") == std::string::npos && shown.find("sig") == std::string::npos);
        assert(shown == "<11 chars>");
    }
    assert(tether::loggable_tag_value("message_type_name", "request_open_session") == "request_open_session");

    std::cout << "tether session handoff checks passed\n";
}
