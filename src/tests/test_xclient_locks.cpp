// XClientService (services/xclient/xclient_service.h) answers each client's gRPC stream on that stream's own thread. It once kept the characters of every
// player in one process-wide vector (`characters_`) behind `chars_mutex_`, plus the id of "the character somebody played last" (`current_play_character_id_`,
// read back through `last_character_name()` and two siblings). Hermes' audit found the races in that vector (docs/audit-findings-2026-09.md); the ownership
// change (docs/accounts.md "Characters") removed the cause: the lobby keeps NO list and no last-play state, every handler reads the database for the CALLER's
// account, so nothing is shared between two streams. The service needs a live database, so this reads its source, as test_class_pass_pins.cpp does for
// GameServer, and pins that: none of those members or accessors comes back; every loop over `worlds_` reads it const and only the constructor assigns it;
// and no reply is sent with any lock held (send() ends in the stream's blocking Write, so a client that stopped reading would hold every other stream
// behind it). The behaviour is tested by test_character_ownership (a player sees and touches only their own characters).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

bool ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// The source with every comment, string literal (raw ones included) and character literal blanked to spaces, newlines kept, so that only code is
// scanned and line numbers still match.
std::string code_only(const std::string& s) {
    std::string out = s;
    const auto blank = [&](size_t from, size_t to) {
        for (size_t k = from; k < to && k < out.size(); ++k)
            if (out[k] != '\n') out[k] = ' ';
    };
    size_t i = 0;
    while (i < s.size()) {
        if (s.compare(i, 2, "//") == 0) {
            size_t end = s.find('\n', i);
            if (end == std::string::npos) end = s.size();
            blank(i, end);
            i = end;
        } else if (s.compare(i, 2, "/*") == 0) {
            size_t end = s.find("*/", i + 2);
            end = end == std::string::npos ? s.size() : end + 2;
            blank(i, end);
            i = end;
        } else if (s[i] == 'R' && i + 1 < s.size() && s[i + 1] == '"' && (i == 0 || !ident_char(s[i - 1]))) {
            const size_t open = s.find('(', i + 2);
            assert(open != std::string::npos);
            const std::string close = ")" + s.substr(i + 2, open - (i + 2)) + "\"";
            const size_t end = s.find(close, open);
            assert(end != std::string::npos);
            blank(i, end + close.size());
            i = end + close.size();
        } else if (s[i] == '"' || s[i] == '\'') {
            const char quote = s[i];
            size_t k = i + 1;
            while (k < s.size() && s[k] != quote) k += s[k] == '\\' ? 2 : 1;
            blank(i, k + 1);
            i = k + 1;
        } else {
            ++i;
        }
    }
    return out;
}

int line_of(const std::string& s, size_t at) {
    return 1 + static_cast<int>(std::count(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
}

// Every whole-word use of `name`.
std::vector<size_t> uses_of(const std::string& code, const std::string& name) {
    std::vector<size_t> found;
    for (size_t at = code.find(name); at != std::string::npos; at = code.find(name, at + 1)) {
        const bool starts = at == 0 || !ident_char(code[at - 1]);
        const bool ends = at + name.size() >= code.size() || !ident_char(code[at + name.size()]);
        if (starts && ends) found.push_back(at);
    }
    return found;
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const std::string source = read_source(root / "src/services/xclient/xclient_service.h");
    const std::string code = code_only(source);
    std::vector<std::string> problems;

    // The global list and the last-play state are gone, and stay gone.
    for (const char* removed : {"characters_", "chars_mutex_", "current_play_character_id_", "last_character_name", "last_character_archetype_id",
                                "last_character_customization_json", "characters_snapshot", "count_chars_in_world", "load_characters"})
        if (!uses_of(code, removed).empty()) problems.push_back(std::string(removed) + " is back in the lobby (it keeps no list of its own)");

    // No reply is sent with a lock held. Walk the code once, keeping the brace depth of every scope that took a lock; a scope's lock goes when its brace closes.
    std::vector<size_t> sends;                                       // send(...) calls
    for (const size_t at : uses_of(code, "send")) {
        const size_t next = code.find_first_not_of(' ', at + 4);
        if (next != std::string::npos && code[next] == '(') sends.push_back(at);
    }
    std::vector<int> locked_at;
    int depth = 0;
    size_t next_send = 0;
    for (size_t i = 0; i < code.size(); ++i) {
        while (next_send < sends.size() && sends[next_send] == i) {
            if (!locked_at.empty()) problems.push_back("send() with a lock held at line " + std::to_string(line_of(code, i)));
            ++next_send;
        }
        if (code[i] == '{') {
            ++depth;
        } else if (code[i] == '}') {
            --depth;
            while (!locked_at.empty() && locked_at.back() > depth) locked_at.pop_back();
        } else if ((code.compare(i, 10, "lock_guard") == 0 || code.compare(i, 11, "unique_lock") == 0 || code.compare(i, 11, "scoped_lock") == 0) &&
                   (i == 0 || !ident_char(code[i - 1]))) {
            locked_at.push_back(depth);
        }
    }
    // The scan saw the file: the handlers send.
    assert(sends.size() >= 15);

    // worlds_ stays as the constructor built it: every range-for over it reads it const, and the constructor's default fill is its only assignment.
    for (const size_t at : uses_of(code, "worlds_")) {
        const size_t colon = code.find_last_not_of(' ', at == 0 ? 0 : at - 1);
        if (colon == std::string::npos || code[colon] != ':') continue;               // not a range-for's range
        const size_t loop = code.rfind("for", at);
        if (code.substr(loop, at - loop).find("const") == std::string::npos)
            problems.push_back("a loop over worlds_ that can write it at line " + std::to_string(line_of(code, at)));
    }
    int assignments = 0;
    for (const size_t at : uses_of(code, "worlds_")) {
        const size_t after = code.find_first_not_of(' ', at + 7);
        if (after != std::string::npos && code[after] == '=' && code[after + 1] != '=') ++assignments;
    }
    if (assignments != 1)
        problems.push_back("worlds_ is assigned " + std::to_string(assignments) + " times; only the constructor's default fill may");

    for (const auto& problem : problems) std::cerr << "xclient_service.h: " << problem << "\n";
    assert(problems.empty());
    std::cout << "xclient lock checks passed: no shared list, " << sends.size() << " send() calls, none under a lock\n";
}
