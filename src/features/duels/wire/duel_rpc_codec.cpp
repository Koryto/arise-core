#include "features/duels/wire/duel_rpc_codec.h"

#include "protocol/emit/rpc_parameters.h"

#include <exception>

namespace aoc::duels {

using aoc::protocol::emit::RpcParameterReader;

std::optional<std::string> DuelRpcCodec::request_name(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        auto name = in.fstring();
        if (in.position() != end) return std::nullopt;
        return name.value_or(std::string{});
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<Guid> DuelRpcCodec::guid(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        Guid out{};
        if (in.present())
            for (auto& word : out) word = static_cast<uint32_t>(in.leaf(32));
        if (in.position() != end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::duels
