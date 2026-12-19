#pragma once
// ============================================================================
//  features/freeholds/net/freehold_views.h
//
//  One connection's view of the freeholds' buildings, wells, storage chests and beds (features/freeholds/net/freehold_buildings.h,
//  docs/freeholds.md, "What stands"): which of an estate's four actors it has open, on which channel, and how far each open has
//  got. A member of ClientState, reset with a new handshake (ClientState::init_sequences): a client that starts again has nothing
//  open, so every estate near it is shown to it afresh.
// ============================================================================
#include "features/freeholds/wire/freehold_open_codec.h"
#include "net/npc/population_delivery.h"

#include <cstdint>
#include <map>
#include <optional>

namespace aoc::freeholds {

struct FreeholdViews {
    /// One actor of an estate open on this connection.
    struct Part {
        aoc::net::PopulationDelivery delivery;
        uint32_t channel = 0;  // the population channel it was opened on
        uint64_t actor = 0;    // the actor's ObjectId, which is also the key the channel pool knows it by
        /// Which Blueprint a building is: BP_MvP_Freehold_01, _02 or _03, the house of its estate's size. None for the well, the
        /// chest and the bed. What stands is compared with what should stand through this, so that the house of an estate that was
        /// given up is closed.
        std::optional<aoc::protocol::emit::FreeholdBuilding> building;
    };

    /// An estate's four actors: its well; its house -- the one building -- while one stands against it; and its storage chest and
    /// its bed, which stand with the house and close with it.
    struct Estate {
        std::optional<Part> well;
        std::optional<Part> building;
        std::optional<Part> chest;
        std::optional<Part> bed;
    };

    /// By FreeholdEstate::id, only for an estate with at least one actor open or going out.
    std::map<int64_t, Estate> estates;

    /// A new handshake: nothing is open here.
    void reset() { estates.clear(); }
};

}  // namespace aoc::freeholds
