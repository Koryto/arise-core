#pragma once
// The one rule for client-supplied text in a log line: a client can put a newline in a chat message, a bug description or a
// message type name, and the next log line is then whatever it wrote. Header-only (src/tests/test_log_text.cpp).
#include <cstddef>
#include <string>
#include <string_view>

namespace aoc::util {

/// `text` as one log-safe line of at most `max` bytes: newline, carriage return, tab, other control bytes below 0x20 and
/// 0x7F become \xNN, a backslash becomes \\, well-formed UTF-8 is kept, a byte that is not well-formed UTF-8 becomes \xNN.
/// A cut is marked with "…" (U+2026) after at most `max` bytes, never inside a sequence or an escape.
inline std::string escape_log_text(std::string_view text, size_t max = 256) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        std::string piece;
        size_t used = 1;
        if (byte == '\\') {
            piece = "\\\\";
        } else if (byte < 0x20 || byte == 0x7F) {
            piece = {'\\', 'x', kHex[byte >> 4], kHex[byte & 15]};
        } else if (byte < 0x80) {
            piece = std::string(1, static_cast<char>(byte));
        } else {
            // A lead byte C2..F4 followed by its continuation bytes 80..BF (overlong and surrogate forms are not checked:
            // the text is only ever printed).
            const size_t length = byte >= 0xF0 && byte <= 0xF4 ? 4 : byte >= 0xE0 && byte <= 0xEF ? 3 : byte >= 0xC2 && byte <= 0xDF ? 2 : 0;
            bool whole = length != 0 && i + length <= text.size();
            for (size_t k = 1; whole && k < length; ++k) whole = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
            if (whole) {
                piece = std::string(text.substr(i, length));
                used = length;
            } else {
                piece = {'\\', 'x', kHex[byte >> 4], kHex[byte & 15]};
            }
        }
        if (out.size() + piece.size() > max) {
            out += "\xE2\x80\xA6";
            return out;
        }
        out += piece;
        i += used;
    }
    return out;
}

}  // namespace aoc::util
