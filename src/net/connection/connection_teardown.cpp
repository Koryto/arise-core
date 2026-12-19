// Holds the bodies moved out of connection_teardown.h.
// The header's own file comment explains the thing.
#include "net/connection/connection_teardown.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

bool advance_position_reference(std::optional<uint16_t>& last_seq, uint16_t seq) {
    const uint16_t delta = last_seq
        ? static_cast<uint16_t>((seq - *last_seq) & ClientState::SEQ_MASK) : uint16_t(1);
    const bool in_order = delta > 0 && delta < 8192;
    if (in_order) last_seq = seq;
    return in_order;
}

std::chrono::seconds idle_limit(const ClientState& cs, bool replay_active) {
    using std::chrono::seconds;
    if (cs.phase < ClientState::HANDSHAKE_COMPLETE) return seconds(30);
    if (cs.position_current) return cs.node_layout_unacknowledged() ? seconds(300) : seconds(60);
    const bool loading = (cs.bootstrap_active || replay_active) && cs.phase == ClientState::CONNECTED;
    if (loading) return seconds(300);
    if (cs.pkt78_emitted) return seconds(300);
    if (cs.nmt_state >= 2) return seconds(120);
    return seconds(30);
}

std::vector<std::string> expired_connections(const ClientTable& clients, bool replay_active,
                                                    std::chrono::steady_clock::time_point now) {
    std::vector<std::string> gone;
    for (const auto& [key, cs] : clients)
        if (idle_expired(cs, replay_active, now)) gone.push_back(key);
    return gone;
}

size_t credit_stall_activity(ClientTable& clients, std::chrono::steady_clock::duration stall,
                             std::chrono::steady_clock::time_point now) {
    if (stall < kStallCreditThreshold) return 0;
    size_t credited = 0;
    for (auto& [key, cs] : clients) {
        (void)key;
        if (cs.bot || cs.closed_by_client || cs.gm_disconnect_requested) continue;
        const auto shifted = cs.last_activity + stall;
        cs.last_activity = shifted > now ? now : shifted;
        ++credited;
    }
    return credited;
}

Departure forget_connection(ClientTable& clients, world_state::WorldState& characters,
                                   CharacterEffectWorld& effects, world::NpcAggro& aggro,
                                   protocol::NetGuidAllocator& guids,
                                   const std::string& key, bool erase) {
    Departure out;
    out.key = key;
    const auto owned = characters.snapshot(key);
    if (auto* cs = clients.find(key)) {
        out.had_record = true;
    }
    if (owned) {
        out.character_id = owned->identity.id;
        effects.unbind_character(owned->identity.id);
    }
    characters.logout(key);
    aggro.forget_player(key);
    if (erase) {
        clients.erase(key);
        guids.release_player_block(key);
    }
    return out;
}

} // namespace aoc::net
