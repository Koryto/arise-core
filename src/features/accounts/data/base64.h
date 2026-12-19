#pragma once
// Unpadded base64, in the two alphabets the account code needs: the standard one for PHC password hashes
// (https://github.com/P-H-C/phc-string-format: "B64 is the standard base64 encoding without padding") and the
// URL-safe one for session tokens. The decoder is strict: only the alphabet, no padding, no leftover
// non-zero bits, so one byte string has exactly one text and a token cannot be written two ways.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

inline std::string b64_encode(std::string_view bytes, bool url) {
    const char* table = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                            : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() * 4 + 2) / 3);
    uint32_t buffer = 0;
    int bits = 0;
    for (const char c : bytes) {
        buffer = (buffer << 8) | static_cast<unsigned char>(c);
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(table[(buffer >> bits) & 0x3F]);
        }
    }
    if (bits > 0) out.push_back(table[(buffer << (6 - bits)) & 0x3F]);
    return out;
}

inline std::optional<std::string> b64_decode(std::string_view text, bool url) {
    std::string out;
    out.reserve(text.size() * 3 / 4);
    uint32_t buffer = 0;
    int bits = 0;
    for (const char c : text) {
        uint32_t value;
        if (c >= 'A' && c <= 'Z') value = static_cast<uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z') value = static_cast<uint32_t>(c - 'a' + 26);
        else if (c >= '0' && c <= '9') value = static_cast<uint32_t>(c - '0' + 52);
        else if (c == (url ? '-' : '+')) value = 62;
        else if (c == (url ? '_' : '/')) value = 63;
        else return std::nullopt;
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    // 6k bits cannot be a whole number of bytes plus 6 or more spare bits, and the spare ones must be zero.
    if (bits >= 6 || (buffer & ((1u << bits) - 1)) != 0) return std::nullopt;
    return out;
}

}  // namespace aoc::accounts
