#pragma once
// Pins on a source file's text, for the tests that read the code they cannot run (GameServer needs a database): the way
// test_class_pass_pins.cpp pins its guards. The text has its carriage returns dropped (the tree is CRLF on Windows), and a pin
// whose anchor is gone fails with the rule that named it, so a rename or a move is told from a rule that broke.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace source_pins {

/// A failed pin: the rule, and what it was looking for, before the assert that stops the run.
inline void fail(const std::string& rule, const std::string& what = {}) {
    std::fprintf(stderr, "[FAIL] %s%s%s\n", rule.c_str(), what.empty() ? "" : ": ", what.c_str());
    assert(false);
}

/// `ok`, or the failure of `rule`.
inline void pin(bool ok, const std::string& rule, const std::string& what = {}) {
    if (!ok) fail(rule, what);
}

/// A source file's text, carriage returns dropped.
inline std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) fail("a source file the pins read is missing", path.string());
    std::ostringstream contents;
    contents << input.rdbuf();
    auto text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

/// The text without its // comments, every line keeping its end. None of the code a pin reads holds a // inside a string.
inline std::string without_comments(std::string_view source) {
    constexpr auto npos = std::string_view::npos;
    std::string out;
    while (!source.empty()) {
        const auto line_end = source.find('\n');
        auto line = source.substr(0, line_end);
        if (const auto comment = line.find("//"); comment != npos) line = line.substr(0, comment);
        out.append(line);
        if (line_end == npos) break;
        out.push_back('\n');
        source.remove_prefix(line_end + 1);
    }
    return out;
}

/// The stretch of `source` from the first `first` to the next `last` (not included); the rule that pinned it is named when
/// either anchor is gone.
inline std::string_view between(std::string_view source, std::string_view first, std::string_view last,
                                const std::string& rule) {
    const auto begin = source.find(first);
    if (begin == std::string_view::npos) fail(rule + ": the text it pins is gone", std::string(first));
    const auto end = source.find(last, begin);
    if (end == std::string_view::npos) fail(rule + ": the text it pins ends nowhere", std::string(last));
    return source.substr(begin, end - begin);
}

/// The files under `root`/src (the tests left out) that call `needle` in code, comments dropped, as paths below src/ in order. Scans .cpp, .h, .inl and .inc.
inline std::vector<std::string> callers(const std::filesystem::path& root, std::string_view needle) {
    std::vector<std::string> out;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "src")) {
        const auto extension = entry.path().extension();
        if (!entry.is_regular_file() || (extension != ".cpp" && extension != ".h" && extension != ".inl" && extension != ".inc")) continue;
        const auto relative = entry.path().lexically_relative(root / "src").generic_string();
        if (relative.rfind("tests/", 0) == 0) continue;
        if (without_comments(read_source(entry.path())).find(needle) != std::string::npos) out.push_back(relative);
    }
    std::sort(out.begin(), out.end());
    return out;
}

/// `text` stands in `chunk`.
inline bool has(std::string_view chunk, std::string_view text) { return chunk.find(text) != std::string_view::npos; }

/// The text with its letters in lower case, for a pin that must not depend on how a word is cased.
inline std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// How often `needle` stands in `text`, the stretches not overlapping.
inline std::size_t occurrences(std::string_view text, std::string_view needle) {
    if (needle.empty()) return 0;
    std::size_t n = 0;
    for (auto at = text.find(needle); at != std::string_view::npos; at = text.find(needle, at + needle.size())) ++n;
    return n;
}

/// How many lines of `text` begin with `statement` after their indentation: a statement in a comment, or in the middle of another line, is not code.
inline std::size_t lines_starting(std::string_view text, std::string_view statement) {
    constexpr auto npos = std::string_view::npos;
    if (statement.empty()) return 0;
    std::size_t n = 0;
    for (auto at = text.find(statement); at != npos; at = text.find(statement, at + statement.size())) {
        const auto line_end = text.rfind('\n', at);
        const auto line_start = line_end == npos ? std::size_t{0} : line_end + 1;
        if (text.find_first_not_of(" \t", line_start) == at) ++n;
    }
    return n;
}

/// `text` with every run of white space as one space and none at its ends, so that a pin on a statement does not depend on how the statement is wrapped.
inline std::string squash(std::string_view text) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

/// Both stand in `chunk`, `second` after the first `first`.
inline bool in_order(std::string_view chunk, std::string_view first, std::string_view second) {
    const auto at = chunk.find(first);
    return at != std::string_view::npos && chunk.find(second, at + first.size()) != std::string_view::npos;
}

}  // namespace source_pins
