#include "features/deconstruction/wire/deconstruction_codec.h"

#include "protocol/emit/rpc_parameters.h"

#include <exception>
#include <stdexcept>
#include <utility>

namespace aoc::protocol::emit {

namespace {

// The last value of the client's enum that is an error: 22 is its cCount and 23 its _MAX
// (client type layout).
constexpr uint8_t kLastError = static_cast<uint8_t>(DeconstructionError::DeconstructionConsumableDisabled);

// One FItemInstance as ItemInstanceCodec writes it, its presence bit first.
void write_item(BunchWriter& out, const PlainItemWireState& item) {
    const auto wire = ItemInstanceCodec::encode_plain(item);
    out.write_bit_range(wire.data(), 0, wire.bit_pos());
}

// An int32 parameter; 0 is its default and is left out.
void write_slot(RpcParameterWriter& w, int32_t slot) {
    if (slot == 0) w.skipped();
    else w.int32(slot);
}

// An FItemInstance parameter; no item is the default and is left out.
void write_reference(RpcParameterWriter& w, const std::optional<PlainItemWireState>& item) {
    if (!item) w.skipped();
    else w.structure([&](BunchWriter& out) { write_item(out, *item); });
}

// An FItemInstance parameter. decode_plain reads the item off the payload on its own cursor, so the reader is put down
// again where it stopped (the way ConstructionCodec::read_contribution_window does after its guid). A sent reference whose
// own presence bit is 0 comes back as no item.
std::optional<PlainItemWireState> read_reference(RpcParameterReader& in, const uint8_t* data, size_t end_bit) {
    if (!in.present()) return std::nullopt;
    size_t at = in.position();
    auto item = ItemInstanceCodec::decode_plain(data, end_bit, at);
    in = RpcParameterReader(data, end_bit, at);
    return item;
}

}  // namespace

std::optional<DeconstructRequest> DeconstructionCodec::read_request(const uint8_t* data, size_t end_bit, size_t pos) {
    try {
        RpcParameterReader in(data, end_bit, pos);
        DeconstructRequest request;
        request.kit_slot = in.int32().value_or(0);
        request.kit = read_reference(in, data, end_bit);
        request.target_slot = in.int32().value_or(0);
        request.target = read_reference(in, data, end_bit);
        return request;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter DeconstructionCodec::encode_request(const DeconstructRequest& request) {
    BunchWriter out;
    RpcParameterWriter w(out);
    write_slot(w, request.kit_slot);
    write_reference(w, request.kit);
    write_slot(w, request.target_slot);
    write_reference(w, request.target);
    return out;
}

BunchWriter DeconstructionCodec::results(DeconstructionError error, const std::vector<PlainItemWireState>& rewards) {
    const auto value = static_cast<uint8_t>(error);
    if (value > kLastError) throw std::invalid_argument("Not an EDeconstructionError the client names");
    BunchWriter out;
    RpcParameterWriter w(out);
    if (value == 0) w.skipped();
    else w.structure([&](BunchWriter& b) { b.write_bits(value, kErrorBits); });
    if (rewards.empty()) w.skipped();
    else w.array(rewards, write_item);
    return out;
}

std::optional<DeconstructionResults> DeconstructionCodec::read_results(const uint8_t* data, size_t end_bit, size_t pos) {
    try {
        RpcParameterReader in(data, end_bit, pos);
        DeconstructionResults answer;
        if (in.present()) {
            const auto value = in.leaf(kErrorBits);
            if (value > kLastError) return std::nullopt;
            answer.error = static_cast<DeconstructionError>(value);
        }
        if (const auto count = in.array_count()) {
            size_t at = in.position();
            for (uint16_t i = 0; i < *count; ++i) {
                auto item = ItemInstanceCodec::decode_plain(data, end_bit, at);
                if (!item) return std::nullopt;
                answer.rewards.push_back(std::move(*item));
            }
        }
        return answer;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace aoc::protocol::emit
