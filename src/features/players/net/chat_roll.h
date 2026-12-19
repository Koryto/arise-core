#pragma once
// A /roll line (EChatCategory ROLL_RANDOM, 131; docs/remote-players.md "Chat", "/roll").
//
// What the client sends, SEEN in the shipping exe (game client, observed on wire): the chat command
// parser at protocol-ref (AChatSystemManager; its one caller protocol-ref), for the category ROLL_RANDOM (`cmp byte ptr [r9],83h`,
// protocol-ref / protocol-ref), rolls the number ITSELF -- rand() & 0x7fff scaled to the range, 1..100 with no argument
// (protocol-ref `mov edx,63h` then `inc edx`, RangeMax 0x64 at protocol-ref), 1..N for "/roll N" (the first word through Atoi64 at
// protocol-ref; N <= 1 leaves the pending message empty, protocol-ref) -- formats UChatWindow::RollResultFormat (+0x7260, the
// `add rdx,7260h` at protocol-ref; client type layout), whose text is the client's LOCTEXT "RollResult"
// "Rolled: {RandomValue} [1 - {RangeMax}]" (built by the UChatWindow constructor, protocol-ref), into
// AChatSystemManager::PendingChatMessage (+0x380, protocol-ref) and sets CurrentChatCategory (+0x390) to 131. That pending
// message is what any chat line sends (SendChatMessage, 371): so a /roll reaches the server as an ordinary chat line of
// category 131 whose quote is "Rolled: 57 [1 - 100]", the number the client chose. INFERRED: that the client draws nothing
// itself and shows the server's echo, as it does for SAY (the sender's own line comes back, chat_routing.h).
//
// The number is the client's, so a line read back verbatim can say anything ("Rolled: 100 [1 - 100]" every time). With
// AOC_CHAT_ROLL=server the server keeps the client's range and text and replaces the number with its own draw.
//
// The quote is read without knowing the client's language: the LAST "[...]" holding "1 - M" is the range, and the last number
// before it the value. Only spaces may follow the range, and the client's words before the number and between it and the
// range hold no digit and no bracket (ASCII or fullwidth), so a modified client cannot put a second, made-up roll beside the
// server's ("Rolled: 100 [1 - 100] Rolled: 1 [1 - 2]", "Rolled: 37 [1 - 100] jk 100"); such a line is echoed to its sender
// only. Not caught: digits of other scripts in those words.
//
// FText::AsNumber groups digits by culture ("1,000" in English, "1.000", "1 000"), so a number here is digits with single
// separators (',', '.', '\'', ' ', U+00A0, U+202F) between them; the rewrite groups the server's number with
// the separator the client's range used. Pure; test_chat_routing.
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>

namespace aoc::net {

struct RollQuote {
    std::string before;     // the text before the value ("Rolled: ")
    std::string between;    // from the value's end to the range's maximum ("] [1 - " minus the bracket: " [1 - ")
    std::string after;      // after the maximum ("]")
    uint64_t value = 0;     // what the client rolled
    uint64_t max = 0;       // RangeMax
    std::string separator;  // the digit-group separator the client's numbers used, empty when none was seen

    /// The same line with `rolled` in place of the client's value.
    std::string with(uint64_t rolled) const;
};

/// The largest range a /roll may name and still be routed: the client takes any int64 above 1, a line beyond this is echoed
/// to its sender only.
inline constexpr uint64_t kMaxRollRange = 2147483647ull;

namespace detail {
/// The length of the digit-group separator at `at` (between two digits), 0 for none.
inline size_t roll_separator_at(std::string_view text, size_t at) {
    if (at >= text.size()) return 0;
    const char c = text[at];
    if (c == ',' || c == '.' || c == '\'' || c == ' ') return 1;
    if (text.compare(at, 2, "\xC2\xA0") == 0) return 2;      // U+00A0
    if (text.compare(at, 3, "\xE2\x80\xAF") == 0) return 3;  // U+202F
    return 0;
}
inline bool roll_digit(std::string_view text, size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '9'; }

/// Whether the client's text around its number holds nothing that reads as a number or a range: no digit, no bracket, nor their
/// fullwidth forms (U+FF10..U+FF19, U+FF3B, U+FF3D). The client's own words ("Rolled: ") never do; a modified client's
/// "Rolled: 100 [1 - 100] Rolled: " before the real line would show a top roll beside the server's.
inline bool roll_text_plain(std::string_view text) {
    for (size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if ((c >= '0' && c <= '9') || c == '[' || c == ']') return false;
        if (text.compare(at, 2, "\xEF\xBC") == 0 && at + 2 < text.size()) {
            const auto next = static_cast<unsigned char>(text[at + 2]);
            if ((next >= 0x90 && next <= 0x99) || next == 0xBB || next == 0xBD) return false;
        }
    }
    return true;
}

/// The number that starts at `from`: its value, where it ends and the first separator it used. nullopt when no digit is there
/// or it overflows.
struct RollNumber {
    uint64_t value = 0;
    size_t end = 0;
    std::string separator;
};
inline std::optional<RollNumber> roll_number_at(std::string_view text, size_t from) {
    if (!roll_digit(text, from)) return std::nullopt;
    RollNumber out;
    size_t at = from;
    while (true) {
        while (roll_digit(text, at)) {
            const uint64_t digit = static_cast<uint64_t>(text[at] - '0');
            if (out.value > (UINT64_MAX - digit) / 10) return std::nullopt;
            out.value = out.value * 10 + digit;
            ++at;
        }
        const size_t sep = roll_separator_at(text, at);
        if (sep == 0 || !roll_digit(text, at + sep)) break;
        if (out.separator.empty()) out.separator = std::string(text.substr(at, sep));
        at += sep;
    }
    out.end = at;
    return out;
}
}  // namespace detail

/// "Rolled: 57 [1 - 100]" read back: nullopt when the line is not a roll (no "[1 - M]" at its end -- nothing but spaces may
/// follow the bracket --, no number before it, a value outside 1..M, M below 2 or above kMaxRollRange, or a digit or a bracket
/// in the text before the number or between it and the range, detail::roll_text_plain).
inline std::optional<RollQuote> parse_roll_quote(std::string_view quote) {
    const size_t open = quote.rfind('[');
    if (open == std::string_view::npos) return std::nullopt;
    const size_t close = quote.find(']', open);
    if (close == std::string_view::npos) return std::nullopt;
    for (size_t at = close + 1; at < quote.size(); ++at)
        if (quote[at] != ' ' && quote[at] != '\t') return std::nullopt;
    // Inside the brackets: "1", optional spaces, '-', optional spaces, M -- nothing else.
    size_t at = open + 1;
    while (at < close && quote[at] == ' ') ++at;
    if (at >= close || quote[at] != '1' || detail::roll_digit(quote, at + 1)) return std::nullopt;
    ++at;
    while (at < close && quote[at] == ' ') ++at;
    if (at >= close || quote[at] != '-') return std::nullopt;
    ++at;
    while (at < close && quote[at] == ' ') ++at;
    const auto max = detail::roll_number_at(quote, at);
    if (!max || max->end != close || max->value < 2 || max->value > kMaxRollRange) return std::nullopt;
    // The value: the last number before the bracket, read from its first digit.
    size_t end = open;
    while (end > 0 && !detail::roll_digit(quote, end - 1)) --end;
    if (end == 0) return std::nullopt;
    size_t start = end;
    while (start > 0) {
        if (detail::roll_digit(quote, start - 1)) { --start; continue; }
        // A separator between two digits belongs to the number.
        bool joined = false;
        for (const size_t width : {size_t{1}, size_t{2}, size_t{3}}) {
            if (start < width + 1) continue;
            if (detail::roll_separator_at(quote, start - width) == width && detail::roll_digit(quote, start - width - 1)) {
                start -= width;
                joined = true;
                break;
            }
        }
        if (!joined) break;
    }
    const auto value = detail::roll_number_at(quote, start);
    if (!value || value->end != end || value->value < 1 || value->value > max->value) return std::nullopt;
    if (!detail::roll_text_plain(quote.substr(0, start)) || !detail::roll_text_plain(quote.substr(end, open - end)))
        return std::nullopt;
    RollQuote out;
    out.before = std::string(quote.substr(0, start));
    out.between = std::string(quote.substr(end, at - end));
    out.after = "]";
    out.value = value->value;
    out.max = max->value;
    out.separator = !max->separator.empty() ? max->separator : value->separator;
    return out;
}

inline std::string RollQuote::with(uint64_t rolled) const {
    const std::string digits = std::to_string(rolled);
    const auto grouped = [this](const std::string& plain) {
        if (separator.empty() || plain.size() <= 3) return plain;
        std::string out;
        const size_t head = plain.size() % 3;
        for (size_t i = 0; i < plain.size(); ++i) {
            if (i != 0 && i >= head && (i - head) % 3 == 0) out += separator;
            out += plain[i];
        }
        return out;
    };
    return before + grouped(digits) + between + grouped(std::to_string(max)) + after;
}

}  // namespace aoc::net
