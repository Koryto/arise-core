#pragma once
// Chat on the wire (docs/chat-commands.md).
//
// The client sends SendChatMessage(FChatData); decoded from a captured say
// message the parameter is
//
//   [1 sent][1 m_bIsSelf][FString SubjectName][FName Subject]
//   [FString TargetName][2 bits TargetGender][FName Target]
//   [FText Verb2nd][FText Verb3rd][FString Quote][FName Language]
//   [1 bCanLanguageBeUnderstood][8 bits ChatCategory][float DistanceSquared]
//   [1 bSentFromGM][float LocationX][float LocationY][FString EmblemDecorators]
//   [FItemInstance ItemAssociatedData]
//
// with FStrings as int32 length + characters (negative length: UTF-16),
// FNames as [1][SIP index] when hardcoded or [0][FString][int32 number],
// and the verb FTexts as [u32 flags][int8 history 0][FString namespace]
// [FString key][FString source] on a typed message, or [u32 flags]
// [int8 history -1][u32 bHasCultureInvariantString] -- and the string if it
// is set -- on the client's own notices. The server reads the sender, the
// text, the category and TargetName (the recipient of a whisper) and ignores
// the rest.
//
// The server prints chat through ClientReceiveChatMessages(TArray<
// FClientSendChatData>): [1 sent][u16 count] then per line [FString Message]
// [FString From][8 bits Category][FString Decoration][1 bGM][FItemInstance
// ItemData], the item empty (its one "valid" bit clear). EChatCategory has
// 148 values, so the enum takes CeilLogTwo(148) = 8 bits; with that width
// the captured say message ends exactly at its payload boundary.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// EChatCategory values the server uses, as the SDK numbers them
// (client type layout). Skill, SKILL = 61 there (:731), is
// one it only receives: the client's own "You have earned N skill points!",
// sent twice at every login, carries it -- all 16 in the server captures of
// 2026-09-22, and the one test_chat_message_codec decodes. SysBroadcast,
// SYSBROADCAST = 124 (:794), is retail's one sender-less system line seen in
// capture: "You have discovered the Flame and Formula Emberspring."
// (pcaps/pcap_zip_all.zip "aoc character Emberspring reference trace", S>C
// pkt_idx 143), which test_chat_message_codec checks bit for bit. The four
// channels the server routes between players: SHOUT = 10, GUILDSAY = 31,
// TELL = 45, GLOBAL = 50 (client type layout
// 680, 701, 715, 720). Party chat: GROUPLEADERSAY = 17, GROUPSAY = 18, GROUPSHOUT = 19 (:687-689); only 18 is captured (C>S 371 cat 18 and the
// sender's echo {"aight ty", "QiyanaSupport", 18}, wire fixture social/chat/talking_in_party_chat/aoc_rogue_talking_in_party_cha_20260204_085717.pcap),
// the meaning of 17 and 19 is UNVERIFIED. Raid chat: RAIDLEADERSAY = 21, RAIDSAY = 22, RAIDSHOUT = 23 and squad chat: SQUADLEADERSAY = 24, SQUADSAY = 25,
// SQUADSHOUT = 26 (:691-696); none is captured, which of them the client sends from its raid HUD is not known (#527).
// The chat tabs Citizen, LFG and Trade (#1758) are read as CITIZENSHIP = 49, RECRUITING = 54, TRADE_CHAT = 55 (:719, 723, 724;
// INFERRED from the names, no tab's categories were read). Retail
// sent RECRUITING lines to a client (7 of the 240 captured received lines, docs/open-defects.md "Live 2026-09-24");
// no capture holds a CITIZENSHIP or TRADE_CHAT line.
enum class ChatCategory : uint8_t {
    Default = 2, Status = 4, Motd = 5, Say = 9, Shout = 10, GroupLeaderSay = 17, GroupSay = 18, GroupShout = 19,
    RaidLeaderSay = 21, RaidSay = 22, RaidShout = 23, SquadLeaderSay = 24, SquadSay = 25, SquadShout = 26,
    GuildSay = 31, Tell = 45, Citizenship = 49, Global = 50, Recruiting = 54, TradeChat = 55, Skill = 61, SysBroadcast = 124,
    // ROLL_RANDOM = 131 (client type layout): a /roll line (features/players/net/chat_roll.h).
    RollRandom = 131
};

// A received SendChatMessage.
struct ChatMessage {
    bool is_self = false;
    std::string subject_name; // the sender as the client names itself
    std::string target_name;  // the recipient of a whisper (FChatData::TargetName)
    std::string quote;        // the typed text
    uint8_t category = 0;     // EChatCategory
};

// One line for ClientReceiveChatMessages.
struct ChatLine {
    std::string message;
    std::string from;
    uint8_t category = static_cast<uint8_t>(ChatCategory::Say);
    std::string decoration;
    bool gm = false;
};

class ChatMessageCodec {
public:
    static constexpr size_t kMaxStringChars = 1024;
    static constexpr int kCategoryBits = 8;

    // Decodes the RPC parameter from its send bit up to the category; the
    // fields after it are not read. Throws on input the codec cannot follow.
    static ChatMessage decode(const uint8_t* data, size_t bit_count, size_t pos, size_t max_string_chars = kMaxStringChars);
    // The ClientReceiveChatMessages parameter.
    static BunchWriter receive_messages(const std::vector<ChatLine>& lines);
    // A long staff message is split into bounded UTF-16-sized lines before the ordinary RPC writer handles it.
    // This delivery budget follows the existing 1024-unit defensive FString reader, not a claimed retail text limit.
    static std::vector<ChatLine> message_parts(const ChatLine& line);
    // FString as the client writes it: ASCII as bytes, anything else as UTF-16.
    static void write_fstring(BunchWriter& out, const std::string& text);
    // Reads an FString at `pos` (for tests and tools); advances `pos`.
    static std::string read_fstring(const uint8_t* data, size_t bit_count, size_t& pos, size_t max_string_chars = kMaxStringChars) {
        size_t units = 0;
        return read_fstring_counted(data, bit_count, pos, units, max_string_chars);
    }
    // The same, and `units` receives the wire's own count: |Num| - 1, a byte for an ANSI string, a UTF-16 unit for a wide one, 0 if empty.
    static std::string read_fstring_counted(const uint8_t* data, size_t bit_count, size_t& pos, size_t& units, size_t max_string_chars = kMaxStringChars) {
        Reader in{data, (bit_count + 7) / 8, bit_count, pos, max_string_chars};
        auto text = in.fstring();
        units = in.last_units;
        return text;
    }

private:
    struct Reader {
        const uint8_t* data; size_t data_len; size_t bit_count; size_t& pos;
        size_t max_string_chars = kMaxStringChars;
        size_t last_units = 0;  // |Num| - 1 of the last fstring()
        uint64_t bits(int n) {
            if (pos + n > bit_count) throw std::invalid_argument("Chat parameter truncated");
            return ue5::read_bits(data, data_len, pos, n);
        }
        bool bit() { return bits(1) != 0; }
        std::string fstring();
        void fname() {
            if (bit()) { for (int i = 0; i < 10; ++i) if ((bits(8) & 1) == 0) return; throw std::invalid_argument("Bad packed name"); }
            fstring(); bits(32);
        }
        // FArchive writes a bool as a uint32.
        bool archive_bool();
        void ftext();
    };
    static std::u16string utf16(const std::string& utf8);
    static std::string utf8(const std::u16string& units);
};
}
