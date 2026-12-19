#pragma once
// Optional seam for an out-of-band client-mod text channel carried over chat RPCs.
// Standalone core builds link no_client_mod.cpp (enabled() is false, request_of() returns nullopt).
// Downstream modules (e.g. modules/qol) provide the real prefix, request routing, and ListAdditions loader.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/chat_message_codec.h"

namespace aoc::client_mod {

inline constexpr uint32_t kReplyField = 208;
inline constexpr std::string_view kHello = "hello";
inline constexpr size_t kReplyBudget = 900;
inline constexpr size_t kMaxPageDigits = 5;

/// True when a client-mod channel implementation is linked and active.
bool enabled();

/// Channel prefix configured by the linked client-mod module (empty when disabled).
std::string_view prefix();

/// Extracts the request payload after the channel prefix, or nullopt when disabled or non-matching.
std::optional<std::string_view> request_of(std::string_view message);

/// Parses a 1..kMaxPageDigits decimal page number (no sign or whitespace).
inline std::optional<size_t> page_of(std::string_view word) {
    if (word.empty() || word.size() > kMaxPageDigits) return std::nullopt;
    size_t page = 0;
    for (const char c : word) {
        if (c < '0' || c > '9') return std::nullopt;
        page = page * 10 + static_cast<size_t>(c - '0');
    }
    return page;
}

/// Default answer for unhandled mod requests (without prefix).
std::string answer(std::string_view request);

/// Serializes ClientOutputStringToChatLog parameters for `reply` with the active channel prefix.
aoc::protocol::emit::BunchWriter reply_parameters(std::string_view reply);

}  // namespace aoc::client_mod
