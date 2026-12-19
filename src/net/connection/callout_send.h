#pragma once
// A line of text on a connection's callout queue (protocol/emit/callout_codec.h): the stamp every callout gets (the
// moment and a random map key) and the queue bookkeeping around its send, shared by the components that call out
// (NodeTaxes, MayorMessages, ConstructionDelivery).
#include "net/connection/client_state.h"
#include "protocol/emit/callout_codec.h"
#include "util/random_hex.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <random>
#include <string>

namespace aoc::net {

struct CalloutStamp {
    uint64_t ticks = 0;
    std::array<uint32_t, 4> key{};
};

/// Now, and a random FGuid for the queue's map key.
inline CalloutStamp new_callout_stamp() {
    static std::mt19937_64 guids{aoc::util::random_seed64()};
    const uint64_t high = guids(), low = guids();
    return {aoc::protocol::emit::CalloutCodec::ticks_of(std::chrono::system_clock::now()),
            {static_cast<uint32_t>(high >> 32), static_cast<uint32_t>(high), static_cast<uint32_t>(low >> 32),
             static_cast<uint32_t>(low)}};
}

/// Adds `callout` to the connection's queue and sends the delta on the controller (field 115) through
/// `send_rpc(cs, client_key, field, parameters) -> bool`; the queue takes the entry only when the send went out.
/// False when the queue is full (nothing sent) or the send failed.
template <class SendRpc>
bool send_callout(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::Callout& callout,
                  SendRpc&& send_rpc) {
    namespace emit = aoc::protocol::emit;
    if (cs.callouts.full()) return false;
    const auto next = cs.callouts.next();
    if (!send_rpc(cs, client_key, emit::CalloutCodec::kCalloutQueueReplicationField,
                  emit::CalloutCodec::added(next.array_key, next.base_key, next.item_id, callout)))
        return false;
    cs.callouts.added();
    return true;
}

}  // namespace aoc::net
