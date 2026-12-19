// Holds the bodies moved out of home_attunement_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/home_attunement_codec.h"

#include <exception>

namespace aoc::protocol::emit {

BunchWriter HomeAttunementCodec::interact_parameters(const InteractRequest& request) {
        BunchWriter out;
        out.write_bit(1);
        write_intrepid_guid(out, request.interactable);
        out.write_bit(1);
        out.write_uint16(static_cast<uint16_t>(request.counter));
        if (request.zone_id) {
            out.write_bit(1);
            out.write_uint16(*request.zone_id);
        } else {
            out.write_bit(0);
        }
        return out;
}

std::optional<HomeAttunementCodec::InteractRequest> HomeAttunementCodec::read_interact(const uint8_t* data,
                                                                                       size_t data_len,
                                                                                       size_t position,
                                                                                       uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        if (pos + 1 > end || !ue5::read_bits(data, data_len, pos, 1)) return std::nullopt;
        if (pos + 128 > end) return std::nullopt;
        InteractRequest out;
        out.interactable = read_intrepid_guid(data, data_len, pos);
        if (pos + 1 > end) return std::nullopt;
        if (ue5::read_bits(data, data_len, pos, 1)) {
            if (pos + 16 > end) return std::nullopt;
            out.counter = static_cast<int16_t>(ue5::read_bits(data, data_len, pos, 16));
        }
        if (pos + 1 <= end && ue5::read_bits(data, data_len, pos, 1)) {
            if (pos + 16 > end) return std::nullopt;
            out.zone_id = static_cast<uint16_t>(ue5::read_bits(data, data_len, pos, 16));
        }
        return out;
}

BunchWriter HomeAttunementCodec::set_home_parameters(bool yes) {
        BunchWriter out;
        RpcParameterWriter(out).boolean(yes);
        return out;
}

std::optional<bool> HomeAttunementCodec::read_set_home(const uint8_t* data, size_t position, uint64_t bits) {
        try {
            RpcParameterReader in(data, position + static_cast<size_t>(bits), position);
            return in.boolean();
        } catch (const std::exception&) {
            return std::nullopt;
        }
}

BunchWriter HomeAttunementCodec::prompt_parameters(uint64_t attune_record) {
        BunchWriter out;
        RpcParameterWriter(out).int64(attune_record);
        return out;
}

BunchWriter HomeAttunementCodec::result_parameters(uint64_t attune_record, bool result) {
        BunchWriter out;
        RpcParameterWriter writer(out);
        writer.int64(attune_record);
        writer.boolean(result);
        return out;
}

BunchWriter HomeAttunementCodec::notify_parameters(const FIntrepidNetworkGUID& spawner) {
        BunchWriter out;
        out.write_bit(1);
        write_intrepid_guid(out, spawner);
        return out;
}

}  // namespace aoc::protocol::emit
