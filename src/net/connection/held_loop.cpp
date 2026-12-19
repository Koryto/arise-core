// Holds the body moved out of GameServer (features/combat/net/game_server_combat.cpp).
// The header's own file comment explains the thing.
#include "net/connection/held_loop.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>

#include <spdlog/spdlog.h>

namespace aoc::net {

void take_back_unreached(ClientState& cs, uint64_t ability_id, const std::string& name) {
    const auto now = std::chrono::steady_clock::now();
    const auto before = cs.pending_hits.size();
    cs.pending_hits.erase(std::remove_if(cs.pending_hits.begin(), cs.pending_hits.end(),
                                         [&](const ClientState::PendingHit& hit) {
                                             return hit.ability_id == ability_id && unreached(hit, now);
                                         }),
                          cs.pending_hits.end());
    if (const auto taken = before - cs.pending_hits.size())
        spdlog::info("[Combat] {} let go: {} shot(s) of passes never reached taken back", name, taken);
}

}  // namespace aoc::net
