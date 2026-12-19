#include "features/chat_ignore/wire/chat_ignore_codec.h"

#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <exception>
#include <limits>
#include <stdexcept>
#include <utility>

namespace aoc::chat_ignore {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ChatMessageCodec;
using aoc::protocol::emit::RpcParameterReader;
using aoc::protocol::emit::RpcParameterWriter;

bool ChatIgnoreCodec::handles(uint32_t field) {
    return field == kServerIgnoreCharacter || field == kServerRemoveIgnoreCharacter;
}

std::optional<Request> ChatIgnoreCodec::read_request(uint32_t field, const uint8_t* data,
                                                    size_t data_len, size_t payload_end,
                                                    size_t position) {
    if (!handles(field) || position > payload_end || payload_end > std::numeric_limits<size_t>::max() - 7 ||
        (payload_end + 7) / 8 > data_len || (payload_end && !data))
        return std::nullopt;
    try {
        RpcParameterReader reader(data, payload_end, position);
        const bool present = reader.present();
        size_t pos = reader.position();
        std::string name;
        if (present) name = ChatMessageCodec::read_fstring(data, payload_end, pos);
        if (pos != payload_end) return std::nullopt;
        return Request{field == kServerIgnoreCharacter ? Action::Add : Action::Remove, std::move(name)};
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter ChatIgnoreCodec::ignored_names_properties(const std::vector<std::string>& names) {
    if (names.size() > UINT16_MAX) throw std::invalid_argument("ignore array exceeds its u16 length");
    std::vector<NameChange> changes;
    changes.reserve(names.size());
    for (size_t i = 0; i < names.size(); ++i)
        changes.push_back({static_cast<uint16_t>(i + 1), names[i]});
    return ignored_names_delta(static_cast<uint16_t>(names.size()), changes);
}

BunchWriter ChatIgnoreCodec::ignored_names_delta(uint16_t length, const std::vector<NameChange>& changes) {
    BunchWriter out;
    // Native ReceiveProperties protocol-ref and the exact sparse append/remove
    // captures: checksum0, handle81, u16 length, indexed FString leaves, two ends.
    // docs/chat-ignore.md records the packet frames and native reader chain.
    out.write_bit(0);
    out.write_sip(kIgnoredCharacterNames);
    out.write_uint16(length);
    uint16_t previous = 0;
    for (const auto& change : changes) {
        if (!change.index || change.index > length || change.index <= previous)
            throw std::invalid_argument("ignore array changes must be ordered valid one-based slots");
        previous = change.index;
        out.write_sip(change.index);
        ChatMessageCodec::write_fstring(out, change.name);
    }
    out.write_sip(0);
    out.write_sip(0);
    return out;
}

BunchWriter ChatIgnoreCodec::response_parameters(bool ignored, const std::string& name) {
    // EChatResponseType, client type layout; both captured.
    constexpr uint8_t kAddedToIgnore = 5;
    constexpr uint8_t kRemovedFromIgnore = 6;
    BunchWriter out;
    RpcParameterWriter parameters(out);
    // Frames29680/29983: [1 enum written][3 bits 5/6][1 name written][FString].
    // The three-bit enum width consumes these captured parameters exactly;
    // docs/chat-ignore.md records the decoder and bit-identical round trips.
    parameters.structure([&](BunchWriter& value) { value.write_bits(ignored ? kAddedToIgnore : kRemovedFromIgnore, 3); });
    parameters.structure([&](BunchWriter& value) { ChatMessageCodec::write_fstring(value, name); });
    return out;
}

}  // namespace aoc::chat_ignore
