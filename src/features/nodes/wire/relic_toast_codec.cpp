#include "features/nodes/wire/relic_toast_codec.h"

#include <exception>

namespace aoc::protocol::emit {

namespace {
void write_int64_or_default(RpcParameterWriter& writer, int64_t value) {
    if (value == 0) {
        writer.skipped();
    } else {
        writer.int64(static_cast<uint64_t>(value));
    }
}
}  // namespace

BunchWriter RelicToastCodec::encode(const RelicToastParams& params) {
    BunchWriter out;
    RpcParameterWriter writer(out);
    write_int64_or_default(writer, params.zoi_record_id);
    write_int64_or_default(writer, params.poi_record_id);
    write_int64_or_default(writer, params.relic_record_id);
    return out;
}

std::optional<RelicToastParams> RelicToastCodec::decode(const uint8_t* data, size_t bit_count, size_t position) {
    try {
        RpcParameterReader reader(data, bit_count, position);
        RelicToastParams out;
        if (const auto zoi = reader.int64()) out.zoi_record_id = static_cast<int64_t>(*zoi);
        if (const auto poi = reader.int64()) out.poi_record_id = static_cast<int64_t>(*poi);
        if (const auto relic = reader.int64()) out.relic_record_id = static_cast<int64_t>(*relic);
        if (reader.position() != bit_count) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
