#pragma once

#include "net/npc/population_delivery.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace aoc::net {

// One connection's receipt for a summoned pet. A partial open is retained
// unchanged until its remaining fragments are delivered, then retired before
// a different pet generation can reuse the actor's reference on this client.
struct PetActorView : PopulationDelivery {
    protocol::emit::FIntrepidNetworkGUID actor{};
    uint64_t generation = 0;
    uint64_t owner_actor = 0;
    bool retiring = false;
    uint32_t stats_key = 0;
    uint32_t effects_key = 0;
    std::set<uint32_t> effects_shown;
    std::map<uint32_t, std::chrono::steady_clock::time_point> effect_deadlines;
    std::optional<std::array<float, 4>> pools_sent;
    uint32_t shields_key = 0;
    std::optional<std::vector<std::pair<std::array<uint32_t, 4>, float>>> shields_sent;
    std::optional<std::array<double, 5>> movement_sent;
    bool deck_sent = false;
    // The pet's ActiveTargets (Offensive, Defensive object ids) as last sent on this connection (`show_pet_swing`).
    std::optional<std::array<uint64_t, 2>> targets_sent;
    uint16_t base_id_sent = 0;

    bool known(uint64_t current_generation) const;
};

}  // namespace aoc::net
