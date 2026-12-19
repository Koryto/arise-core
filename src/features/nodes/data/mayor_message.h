#pragma once
// A node's mayor message (FAoCNodeSummary.MayorMessage, the text the node's summary window shows) and what a mayor may
// set (protocol notes, "888 -> 232 MayorMessage").
#include <cstdint>
#include <string>

namespace aoc::world {

struct MayorMessage {
    std::string text;
    int64_t edited_at = 0;  // unix seconds of the edit; 0 for a node that never had one
};

// FAoCNodeSummary.NextMayorMessageEditTime is the last edit plus this. Two retail observations in
// aoc_cleric_changing_mayors_mess_20260208_200038.pcap: every 232 before the edit carries 60 (last edit 0), and the 232 of
// frame 3941 carries 1770577367, exactly 60 s after the callout's creation time (2026-02-08 19:01:47.101 UTC, frame 3943).
// The retail Config constant behind it (UAoCRecordConstants::MayorMessageCooldownSeconds, client type layout)
// is not exported in this repo.
inline constexpr int64_t kMayorMessageCooldownSeconds = 60;

// The longest message the server takes, in characters. NOT a retail number: the client's own limit is
// UAoCRecordConstants::MaxMayorMessageLength (client type layout, a Config value this repo has not
// exported) and UNodeSummaryPanel::MayorMessageCharacterLimit (:9534); the capture proves only that 127 characters
// (frame 3933) are allowed. It is ChatMessageCodec::kMaxStringChars, the bound the codec already puts on every FString
// the server reads (the NUL included), so the client's own, smaller, limit decides in practice.
inline constexpr size_t kMayorMessageMaxLength = 1024;

// Why `text` is not a message a mayor may set, empty when it is. The edit box is a UMultiLineEditableText
// (client type layout), so line breaks and tabs are input; any other control character, and the DEL,
// are not. Length counts characters (UTF-8 lead bytes), not bytes.
inline std::string mayor_message_problem(const std::string& text) {
    size_t characters = 0;
    for (const unsigned char c : text) {
        if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7f) return "it holds a control character";
        if ((c & 0xC0) != 0x80) ++characters;
    }
    if (characters > kMayorMessageMaxLength) return "it is longer than " + std::to_string(kMayorMessageMaxLength) + " characters";
    return {};
}

}  // namespace aoc::world
