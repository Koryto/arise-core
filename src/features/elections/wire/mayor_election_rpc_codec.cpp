#include "features/elections/wire/mayor_election_rpc_codec.h"

#include "protocol/emit/rpc_parameters.h"

#include <exception>

namespace aoc::protocol::emit {

std::optional<std::vector<CitizenshipGuid>> MayorElectionRpcCodec::read_ranked_vote(const uint8_t* data,
                                                                                     size_t bit_count, size_t pos) {
    try {
        if (pos > bit_count) return std::nullopt;
        RpcParameterReader in(data, bit_count, pos);
        const auto count = in.array_count();
        std::vector<CitizenshipGuid> out;
        if (!count) return out;  // not written: no candidates
        if (*count > kMaxRankedGuids) return std::nullopt;
        if (bit_count - in.position() < static_cast<size_t>(*count) * 128) return std::nullopt;
        out.reserve(*count);
        for (uint16_t i = 0; i < *count; ++i) {
            CitizenshipGuid guid{};
            for (auto& word : guid) word = static_cast<uint32_t>(in.leaf(32));
            out.push_back(guid);
        }
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

BunchWriter MayorElectionRpcCodec::ranked_vote(const std::vector<CitizenshipGuid>& guids) {
    BunchWriter out;
    RpcParameterWriter w(out);
    if (guids.empty()) {
        w.skipped();
        return out;
    }
    w.array(guids, [](BunchWriter& b, const CitizenshipGuid& guid) {
        for (const auto word : guid) b.write_uint32(word);
    });
    return out;
}

}  // namespace aoc::protocol::emit
