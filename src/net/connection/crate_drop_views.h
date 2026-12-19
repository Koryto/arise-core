#pragma once
// ============================================================================
//  net/connection/crate_drop_views.h
//
//  One connection's part in the crates on the ground (docs/trading.md 4.8,
//  "M5 as built"; net/game_server/crate_drop.inl): which crates it has open
//  and how far each open has got, a General_DropCrate waiting for its
//  montage to put the crate down, a pick-up under way, and the deaths whose
//  crate on the back has been settled (world/death_crate_ledger.h). A
//  member of ClientState, reset with a new handshake; the drop and the
//  pick-up also end with the pawn, the deaths' account does not.
// ============================================================================
#include "net/npc/population_delivery.h"
#include "world/death_crate_ledger.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>

namespace aoc::net {

struct CrateDropViews {
    /// A crate open (or opening) on this connection.
    struct View {
        PopulationDelivery delivery;
        /// CrateMovement's FCrateState send stage (0 = none sent, 1 = water settle sent, 2 = complete; #1972/#1977/#1982).
        uint8_t state_stage = 0;
        /// Monotonic timestamp when `delivery.opened` completed, used to pace water-crate FCrateState settles.
        std::chrono::steady_clock::time_point opened_at{};
        uint32_t visible_key = 0;     // InteractVisibleStateMap's ArrayReplicationKey as sent
    };
    std::map<uint64_t, View> views;  // by the crate's serial

    /// A General_DropCrate confirmed, the crate to come off the back `due`.
    std::optional<std::chrono::steady_clock::time_point> drop_due;

    /// A channel on a crate under way: the crate, when it started, the IC
    /// ticks sent, when it is done, and its input -- 0 picks it up, 1 breaks
    /// it open (CargoActorCodec::kPickUpZone, kBreakOpenZone).
    struct Pickup {
        uint64_t crate = 0;
        std::chrono::steady_clock::time_point started{}, due{};
        uint32_t ticks = 0;
        int64_t input = 0;
    };
    std::optional<Pickup> pickup;

    /// The deaths whose crate on the back was laid down (or found none, or
    /// kept it with the switch off): once a death (`settle_death_crate`).
    /// A pawn opened again mid-death does not forget it.
    aoc::world::DeathCrateLedger death;

    /// The pawn is gone: what it was doing ends.
    void end_pawn() {
        drop_due.reset();
        pickup.reset();
    }
    /// A new handshake: nothing is open here any more.
    void reset() {
        views.clear();
        end_pawn();
        death = {};
    }
};

}  // namespace aoc::net
