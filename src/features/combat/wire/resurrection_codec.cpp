#include "features/combat/wire/resurrection_codec.h"

#include "protocol/emit/rpc_parameters.h"

namespace aoc::protocol::emit {

BunchWriter ResurrectionCodec::prompt(const std::array<uint32_t, 4>& caster_guid) {
    BunchWriter out;
    RpcParameterWriter writer(out);
    // Same FGuid parameter as TradeRpcCodec's captured ClientRequestTrade:
    // presence bit then four uint32 words; a zero guid is the default.
    if (caster_guid == std::array<uint32_t, 4>{}) writer.skipped();
    else writer.structure([&](BunchWriter& body) {
        for (const auto word : caster_guid) body.write_uint32(word);
    });
    return out;
}

std::optional<bool> ResurrectionCodec::response(const uint8_t* data, size_t end_bits, size_t start) {
    if (!data || start > end_bits || end_bits - start != 1) return std::nullopt;
    RpcParameterReader reader(data, end_bits, start);
    return reader.boolean();
}

}  // namespace aoc::protocol::emit
