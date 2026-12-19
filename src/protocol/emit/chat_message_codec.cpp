// Holds the bodies moved out of chat_message_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/chat_message_codec.h"
#include <algorithm>

namespace aoc::protocol::emit {

ChatMessage ChatMessageCodec::decode(const uint8_t* data, size_t bit_count, size_t pos, size_t max_string_chars) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos, max_string_chars};
        if (!in.bit()) throw std::invalid_argument("Chat parameter is not sent");
        ChatMessage out;
        out.is_self = in.bit();
        out.subject_name = in.fstring();
        in.fname();               // Subject
        out.target_name = in.fstring();
        in.bits(2);               // TargetGender
        in.fname();               // Target
        in.ftext();               // Verb2nd
        in.ftext();               // Verb3rd
        out.quote = in.fstring();
        in.fname();               // Language
        in.bit();                 // bCanLanguageBeUnderstood
        out.category = static_cast<uint8_t>(in.bits(kCategoryBits));
        return out;
}

BunchWriter ChatMessageCodec::receive_messages(const std::vector<ChatLine>& lines) {
        if (lines.empty() || lines.size() > 0xffff) throw std::invalid_argument("A chat batch holds 1..65535 lines");
        BunchWriter out;
        out.write_bit(1);
        out.write_uint16(static_cast<uint16_t>(lines.size()));
        for (const auto& line : lines) {
            if (line.category >= (1u << kCategoryBits)) throw std::invalid_argument("Chat category out of range");
            write_fstring(out, line.message);
            write_fstring(out, line.from);
            out.write_bits(line.category, kCategoryBits);
            write_fstring(out, line.decoration);
            out.write_bit(line.gm);
            const auto item = ItemInstanceCodec::empty();
            out.write_bit_range(item.data(), 0, item.bit_pos());
        }
        return out;
}

std::vector<ChatLine> ChatMessageCodec::message_parts(const ChatLine& line) {
    std::vector<ChatLine> parts;
    size_t start = 0, at = 0, units = 0;
    while (at < line.message.size()) {
        const auto first = static_cast<unsigned char>(line.message[at]);
        const size_t width = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        const size_t needed = width == 4 ? 2 : 1;
        if (units + needed >= kMaxStringChars) {
            parts.push_back(line);
            parts.back().message = line.message.substr(start, at - start);
            start = at;
            units = 0;
        }
        at += std::min(width, line.message.size() - at);
        units += needed;
    }
    parts.push_back(line);
    parts.back().message = line.message.substr(start);
    return parts;
}

void ChatMessageCodec::write_fstring(BunchWriter& out, const std::string& text) {
        if (text.empty()) { out.write_int32(0); return; }
        out.write_fstring_ansi(text);
}

std::string ChatMessageCodec::Reader::fstring() {
            const auto length = static_cast<int32_t>(bits(32));
            last_units = 0;
            if (length == 0) return {};
            const bool wide = length < 0;
            const auto count = static_cast<size_t>(wide ? -static_cast<int64_t>(length) : length);
            if (count > max_string_chars) throw std::invalid_argument("Chat string too long");
            last_units = count - 1;  // Num-1, what the client's length compare sees (protocol-ref)
            std::u16string units;
            std::string text;
            for (size_t i = 0; i + 1 < count; ++i) {
                const auto unit = bits(wide ? 16 : 8);
                if (wide) units.push_back(static_cast<char16_t>(unit));
                else text.push_back(static_cast<char>(unit));
            }
            if (bits(wide ? 16 : 8) != 0) throw std::invalid_argument("Chat string without terminator");
            return wide ? utf8(units) : text;
}

bool ChatMessageCodec::Reader::archive_bool() {
            const auto value = bits(32);
            if (value > 1) throw std::invalid_argument("Bad archive bool " + std::to_string(value));
            return value != 0;
}

void ChatMessageCodec::Reader::ftext() {
            bits(32);                               // flags
            const auto history = bits(8);
            // No history still carries a bool, bHasCultureInvariantString,
            // and the string when it is set. Stopping at the history byte
            // left those 32 bits unread, and the next FText's flags byte --
            // 0x02, CultureInvariant -- was taken for a history of 2: every
            // login's two "You have earned N skill points!" notices were
            // refused as "Unsupported FText history 2" (2026-09-22).
            if (history == 0xff) { if (archive_bool()) fstring(); return; }
            if (history == 0) { fstring(); fstring(); fstring(); return; } // Base: namespace, key, source
            throw std::invalid_argument("Unsupported FText history " + std::to_string(history));
}

std::u16string ChatMessageCodec::utf16(const std::string& utf8) { return BunchWriter::utf16(utf8); }

std::string ChatMessageCodec::utf8(const std::u16string& units) {
        std::string out;
        for (size_t i = 0; i < units.size(); ++i) {
            uint32_t code = units[i];
            if (code >= 0xd800 && code < 0xdc00 && i + 1 < units.size()) code = 0x10000 + ((code - 0xd800) << 10) + (units[++i] - 0xdc00);
            if (code < 0x80) out.push_back(static_cast<char>(code));
            else if (code < 0x800) { out.push_back(static_cast<char>(0xc0 | (code >> 6))); out.push_back(static_cast<char>(0x80 | (code & 0x3f))); }
            else if (code < 0x10000) { out.push_back(static_cast<char>(0xe0 | (code >> 12))); out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f))); out.push_back(static_cast<char>(0x80 | (code & 0x3f))); }
            else { out.push_back(static_cast<char>(0xf0 | (code >> 18))); out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f))); out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f))); out.push_back(static_cast<char>(0x80 | (code & 0x3f))); }
        }
        return out;
}

}  // namespace aoc::protocol::emit
