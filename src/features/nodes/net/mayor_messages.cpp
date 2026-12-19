#include "features/nodes/net/mayor_messages.h"

#include "features/nodes/wire/mayor_message_codec.h"
#include "net/connection/callout_send.h"

#include <spdlog/spdlog.h>

#include <exception>

namespace aoc::net {

namespace emit = aoc::protocol::emit;

MayorMessages::MayorMessages(IMayorMessageSink& sink) : sink_(sink) {
    try {
        stored_ = sink_.load_all();
    } catch (const std::exception& ex) {
        unavailable_ = true;
        spdlog::warn("[MayorMessage] The stored messages could not be read ({}); no message is shown and none is "
                     "accepted until the next start", ex.what());
    }
}

const aoc::world::MayorMessage* MayorMessages::get(int64_t node) const {
    const auto it = stored_.find(node);
    return it == stored_.end() ? nullptr : &it->second;
}

void MayorMessages::set(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count,
                        size_t pos) {
    if (!mayor_node) {
        spdlog::warn("[MayorMessage] {}: 888 refused, not a mayor", client_key);
        return;
    }
    const auto node_name = sink_.node_name(mayor_node);
    if (node_name.empty()) {
        spdlog::warn("[MayorMessage] {}: 888 refused, {:#x} is not a node", client_key, static_cast<uint64_t>(mayor_node));
        return;
    }
    if (unavailable_) {
        spdlog::warn("[MayorMessage] {}: 888 refused, the stored messages are unavailable", client_key);
        return;
    }
    const auto text = emit::MayorMessageCodec::read_set(data, bit_count, pos);
    if (!text) {
        spdlog::warn("[MayorMessage] {}: 888 could not be read", client_key);
        return;
    }
    if (const auto problem = aoc::world::mayor_message_problem(*text); !problem.empty()) {
        spdlog::warn("[MayorMessage] {}: 888 refused, {}", client_key, problem);
        return;
    }
    const auto now = sink_.unix_seconds();
    if (const auto* last = get(mayor_node);
        last && now < last->edited_at + aoc::world::kMayorMessageCooldownSeconds) {
        spdlog::warn("[MayorMessage] {}: 888 refused, the last edit of {:#x} was {} s ago (cooldown {} s)", client_key,
                     static_cast<uint64_t>(mayor_node), now - last->edited_at, aoc::world::kMayorMessageCooldownSeconds);
        return;
    }
    const aoc::world::MayorMessage message{*text, now};
    try {
        sink_.save(mayor_node, message);
    } catch (const std::exception& ex) {
        spdlog::warn("[MayorMessage] {}: 888 refused, it could not be stored: {}", client_key, ex.what());
        return;
    }
    stored_[mayor_node] = message;
    spdlog::info("[MayorMessage] {:#x} \"{}\": {} characters", static_cast<uint64_t>(mayor_node), node_name, text->size());
    sink_.message_changed(mayor_node, client_key);
    announce(mayor_node, node_name);
}

void MayorMessages::announce(int64_t node, const std::string& node_name) {
    // Retail sends the callout to the mayor who set the text (aoc_cleric_changing_mayors_mess frame 3943); that it
    // reaches the node's other citizens too is an inference (only the mayor's own client was captured), the same one
    // NodeTaxes::announce makes for the tax callout.
    for (const auto& [client_key, cs] : sink_.citizens(node)) {
        if (cs->callouts.full()) continue;
        const auto stamp = new_callout_stamp();
        const auto callout = emit::MayorMessageCodec::set_callout(node_name, stamp.ticks, stamp.key);
        if (!send_callout(*cs, client_key, callout,
                          [&](ClientState& to, const std::string& key, uint32_t field, const emit::BunchWriter& p) {
                              return sink_.send_controller_rpc(to, to.addr, key, field, p);
                          }))
            spdlog::warn("[MayorMessage] The callout could not be sent to {}", client_key);
    }
}

}  // namespace aoc::net
