// Announcements reach chat even when the on-screen queue is full; long staff lines keep every UTF-8 byte and GM bit.
#undef NDEBUG
#include "features/operations/net/announcement_delivery.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/reliable_actor_fragments.h"
#include "protocol/wire/ue5_primitives.h"

#include <cassert>
#include <map>
#include <set>
#include <string>

int main() {
    ClientTable clients;
    for (const auto* key : {"both", "screen-only", "chat-only", "neither", "loading", "bot"}) {
        auto& client = clients.open(key);
        client.phase = ClientState::CONNECTED;
        client.world_bootstrap_complete = std::string(key) != "loading";
        client.bot = std::string(key) == "bot";
    }
    std::set<std::string> screen_attempts, chat_attempts;
    const auto reached = aoc::operations::deliver_announcement(clients,
        [&](auto&, const std::string& key) { screen_attempts.insert(key); return key == "both" || key == "screen-only"; },
        [&](auto&, const std::string& key) { chat_attempts.insert(key); return key == "both" || key == "chat-only"; });
    assert(reached == 3);
    assert(screen_attempts == chat_attempts && screen_attempts.size() == 4);
    assert(!screen_attempts.contains("loading") && !screen_attempts.contains("bot"));

    using namespace aoc::protocol::emit;
    // 8192 UTF-8 bytes cross both ASCII and supplementary-character boundaries.
    std::string text(1022, 'a');
    while (text.size() + 4 <= 8192) text += "\xf0\x9f\x98\x80";
    while (text.size() < 8192) text += 'z';
    for (const auto category : {ChatCategory::Global, ChatCategory::Tell, ChatCategory::SysBroadcast}) {
        const ChatLine line{text, "ActualGM", static_cast<uint8_t>(category), "", true};
        const auto parts = ChatMessageCodec::message_parts(line);
        assert(parts.size() > 1);
        const auto payload = ChatMessageCodec::receive_messages(parts);
        size_t pos = 0;
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 1);
        assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 16) == parts.size());
        std::string restored;
        for (const auto& part : parts) {
            const auto decoded = ChatMessageCodec::read_fstring(payload.data(), payload.bit_pos(), pos);
            assert(decoded == part.message);
            restored += decoded;
            assert(ChatMessageCodec::read_fstring(payload.data(), payload.bit_pos(), pos) == "ActualGM");
            assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 8) == static_cast<uint8_t>(category));
            assert(ChatMessageCodec::read_fstring(payload.data(), payload.bit_pos(), pos).empty());
            assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 1); // SDK FClientSendChatData::bGM.
            assert(ue5::read_bits(payload.data(), payload.byte_size(), pos, 1) == 0); // Empty ItemData, as captured.
        }
        assert(restored == text && pos == payload.bit_pos());
    }
    const auto plain = ChatMessageCodec::message_parts({"Ordinary", "Player", static_cast<uint8_t>(ChatCategory::Say), "", false});
    assert(plain.size() == 1 && plain.front().message == "Ordinary" && !plain.front().gm);

    // A single non-ASCII character makes the entire FString UTF-16: test that worst wire expansion too.
    for (const auto& announcement : {text, std::string(8190, 'x') + "\xc3\xa9"}) {
        Callout callout;
        callout.message = announcement;
        callout.sent_by_gm = true;
        const auto payload = CalloutCodec::added(2, 0, 1, callout);
        // CalloutCodec's capture-derived field map puts Message at bit193 (callout_codec.h:35).
        size_t pos = 193;
        assert(ChatMessageCodec::read_fstring(payload.data(), payload.bit_pos(), pos, 8193) == announcement);
        assert(payload.bit_pos() < ReliableActorFragments::kMaxPayloadBits);
        assert(!ReliableActorFragments::encode(payload, 3, 1).empty());
    }

    // The ordinary defensive reader stays at its existing limit; only the server's verified GM caller widens it.
    // Field order is the captured FChatData layout documented in chat_message_codec.h:7-13.
    BunchWriter incoming;
    incoming.write_bit(1);
    incoming.write_bit(0);
    ChatMessageCodec::write_fstring(incoming, "ActualGM");
    const auto none_name = [&] { incoming.write_bit(1); incoming.write_bits(0, 8); };
    none_name();
    ChatMessageCodec::write_fstring(incoming, "");
    incoming.write_bits(0, 2);
    none_name();
    for (int i = 0; i < 2; ++i) {
        incoming.write_bits(0, 32);
        incoming.write_bits(0xff, 8);
        incoming.write_bits(0, 32);
    }
    const std::string long_input(4096, 'x');
    ChatMessageCodec::write_fstring(incoming, long_input);
    none_name();
    incoming.write_bit(1);
    incoming.write_bits(static_cast<uint8_t>(ChatCategory::Global), 8);
    bool rejected = false;
    try { ChatMessageCodec::decode(incoming.data(), incoming.bit_pos(), 0); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    assert(ChatMessageCodec::decode(incoming.data(), incoming.bit_pos(), 0, 8193).quote == long_input);
}
