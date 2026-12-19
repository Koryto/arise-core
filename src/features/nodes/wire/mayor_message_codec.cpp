#include "features/nodes/wire/mayor_message_codec.h"

#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <exception>

namespace aoc::protocol::emit {

std::optional<std::string> MayorMessageCodec::read_set(const uint8_t* data, size_t bit_count, size_t position) {
    try {
        RpcParameterReader reader(data, bit_count, position);
        if (!reader.present()) return std::string{};
        size_t pos = reader.position();
        return ChatMessageCodec::read_fstring(data, bit_count, pos);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

Callout MayorMessageCodec::set_callout(std::string_view node_name, uint64_t creation_ticks,
                                       const std::array<uint32_t, 4>& key) {
    Callout callout;
    callout.type = kCalloutType;
    callout.chat_category = kCalloutChatCategory;
    callout.creation_ticks = creation_ticks;
    callout.key = key;
    CalloutFormatText text{kCalloutNamespace, kCalloutKey, kCalloutFormat, {{std::string{}, std::string(node_name)}}};
    text.ordered = true;
    callout.text = std::move(text);
    return callout;
}

}  // namespace aoc::protocol::emit
