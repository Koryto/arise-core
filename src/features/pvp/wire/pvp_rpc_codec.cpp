// Holds the bodies of pvp_rpc_codec.h; the header's own file comment explains the thing.
#include "features/pvp/wire/pvp_rpc_codec.h"

#include "protocol/emit/rpc_parameters.h"

namespace aoc::pvp {

aoc::protocol::emit::BunchWriter PvpRpcCodec::flagging_reason(
    TargetingIntention intention, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target) {
    using aoc::protocol::emit::BunchWriter;
    BunchWriter out;
    aoc::protocol::emit::RpcParameterWriter parameters(out);
    parameters.structure([&](BunchWriter& leaves) { leaves.write_bits(static_cast<uint32_t>(intention), kIntentionBits); });
    if (!target) parameters.skipped();
    else parameters.structure([&](BunchWriter& leaves) { aoc::protocol::emit::write_intrepid_guid(leaves, *target); });
    return out;
}

aoc::protocol::emit::BunchWriter PvpRpcCodec::corruption_delta_for_kill(
    float delta, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target) {
    using aoc::protocol::emit::BunchWriter;
    BunchWriter out;
    aoc::protocol::emit::RpcParameterWriter parameters(out);
    parameters.float32(delta);
    if (!target) parameters.skipped();
    else parameters.structure([&](BunchWriter& leaves) { aoc::protocol::emit::write_intrepid_guid(leaves, *target); });
    return out;
}

aoc::protocol::emit::BunchWriter PvpRpcCodec::corruption_lost_for_dying(float lost) {
    aoc::protocol::emit::BunchWriter out;
    aoc::protocol::emit::RpcParameterWriter parameters(out);
    parameters.float32(lost);
    return out;
}

}  // namespace aoc::pvp
