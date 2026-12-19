#include "features/plots/wire/node_plot_rpc_codec.h"

namespace aoc::protocol::emit {

namespace {
// An omitted int64 parameter is the client leaving it at its default
// (rpc_parameters.h), which every field these three RPCs carry is zero
// at -- not a parse failure, so it reads back as a real 0, not nullopt.
int64_t default_int64(const std::optional<uint64_t>& value) {
    return value ? static_cast<int64_t>(*value) : int64_t{0};
}
}  // namespace

std::optional<PurchaseServiceBuilding> NodePlotRpcCodec::read_purchase_service_building(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader reader(data, bit_count, pos);
        PurchaseServiceBuilding out;
        out.node = default_int64(reader.int64());
        out.plot = default_int64(reader.int64());
        out.building = default_int64(reader.int64());
        out.free = reader.boolean();
        out.skip_player_phase = reader.boolean();
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<PurchaseExpansion> NodePlotRpcCodec::read_purchase_expansion(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader reader(data, bit_count, pos);
        PurchaseExpansion out;
        out.node = default_int64(reader.int64());
        out.plot = default_int64(reader.int64());
        out.rank = default_int64(reader.int64());
        out.skip_player_phase = reader.boolean();
        out.free = reader.boolean();
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<CommenceDemolition> NodePlotRpcCodec::read_commence_demolition(const uint8_t* data, size_t bit_count, size_t pos) {
    try {
        RpcParameterReader reader(data, bit_count, pos);
        CommenceDemolition out;
        out.plot = default_int64(reader.int64());
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
