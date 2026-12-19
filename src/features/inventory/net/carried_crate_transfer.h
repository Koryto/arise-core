#pragma once
// The carried crate's transfer to the ground, as the server drives it: the persistence and
// read adapters of CarriedCrateDrop (remove, reread), the drop itself (lay_down), the logout
// drop (depart, drop_departed) and the death drop (settle_death). What the rules cannot do
// themselves -- the inventory stores, the ground crates, the NetGUID allocator, the character
// states, the terrain, the failure classifier of CharacterPersistence -- is the sink's
// (ICarriedCrateTransferSink); the pending transfers are CarriedCrateDrop's.
// Every call runs under GameServer::client_mu_, as CarriedCrateDrop's do.
//
// The rules moved here from net/game_server/carried_crate_transfer.inl, line for line.
#include "features/inventory/net/carried_crate_drop.h"
#include "net/character/character_position.h"

#include <chrono>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

struct CrateDropViews;

/// No logging out with a crate: a character that leaves the world with one
/// on its back leaves it on the ground where it stood. Noted as the
/// connection is forgotten (forget_connection_locked, every departure path),
/// laid down on the next crate tick. A relog that hands the character to a
/// new connection first is no departure of the character and drops nothing.
/// A carrier that leaves while a crate transfer of theirs is unresolved keeps
/// the departure, where they stood, until the component proves the outcome: a
/// committed removal is its own ground crate, a proven noncommit leaves the
/// crate on the back and the departure lays it down. Back in the world by then
/// is a relog, and nothing drops.
struct DepartingCarrier {
    std::string id, name, class_name;
    CharacterPosition position{};
    double facing_deg = 0;
    bool waited = false;  // left while a transfer was unresolved
    std::chrono::steady_clock::time_point retry_at{};  // a proven noncommit is tried again from here
};

/// A character dead on one connection (`key`), as settle_death reads them: who, since when,
/// and where the server last had them (`where`, facing `facing_deg`).
struct DyingCarrier {
    std::string key, id, name, class_name;
    bool dead = false;
    std::chrono::steady_clock::time_point died_at{};
    std::optional<CharacterPosition> where;
    double facing_deg = 0;
};

/// A NetGUID block for a ground crate, and the key it is allocated under.
struct CarriedCrateBlock {
    std::string key;
    aoc::protocol::PlayerNetGuidBlock block;
};

class ICarriedCrateTransferSink {
public:
    /// A reread of one crate instance: the owner's inventory, and whether the instance is registered.
    using InstanceRead = std::pair<std::optional<aoc::items::InventorySnapshot>, bool>;

    virtual ~ICarriedCrateTransferSink() = default;
    /// The owner's inventory lives in memory only (a test bot's), so its removal holds no database commit gate.
    virtual bool memory_held(const std::string& owner_id) = 0;
    /// Takes the carried crate off the owner's back, booked as a crate drop; `commit_gate` holds the commit gate
    /// the durable read-back tries, and says the bags are durable: the crate's row of item.ground_crates (#646)
    /// is then written in the same transaction as the removal, so a restart stands the crate. Throws what the
    /// store throws.
    virtual std::optional<aoc::items::InventorySnapshot> remove_crate(const CarriedCrateDropRequest& request,
                                                                     bool commit_gate) = 0;
    /// The memory-held owner's read of the crate instance, and the durable store's read of it.
    virtual InstanceRead reread_held(const CarriedCrateDropRequest& request) = 0;
    virtual InstanceRead reread_durable(const CarriedCrateDropRequest& request) = 0;
    /// Whether the crate's registration is its own row of item.ground_crates: the row under its instance id, laid by
    /// the request's owner. The durable removal wrote it in its own transaction (`remove_crate` with the commit gate),
    /// and its insert registered the crate (#646, migration 190), so after a committed removal `reread_durable` says
    /// registered and this says why. Asked only for a crate that is no longer in the owner's bags. Throws what the
    /// read throws.
    virtual bool registered_as_ground_row(const CarriedCrateDropRequest& request) = 0;
    /// CharacterPersistence's classifier (nothing_committed): a lost reply or dying backend can report a failure
    /// after the removal committed. The sink answers it, since the library of this file cannot call it.
    virtual bool nothing_committed(const std::exception& failure) = 0;
    /// Another writer's revision got there first (AR002).
    virtual bool stale_revision(const std::exception& failure) = 0;
    /// The owner's inventory, as the server has it. Loads, and throws what the load throws.
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const std::string& owner_id) = 0;
    /// The key and the NetGUID block of a ground crate. The key counts with the other crates' (crate_drop.cpp).
    virtual CarriedCrateBlock allocate_crate_block(const aoc::items::ItemInstance& crate) = 0;
    /// The character is in the world.
    virtual bool in_world(const std::string& character_id) = 0;
    /// config/trade.json's `death_drops_crate`.
    virtual bool death_drops_crate() = 0;
    /// The landscape's own ground, and the other floors (docks, bridges), at a point.
    virtual std::optional<double> ground(double x_cm, double y_cm) = 0;
    virtual std::vector<double> structure_floors(double x_cm, double y_cm) = 0;
    /// "Case of Aelan Relics (quality 1, crate <guid>)", for the log.
    virtual std::string crate_label(const aoc::items::ItemInstance& crate) = 0;
};

class CarriedCrateTransfer {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    CarriedCrateTransfer(CarriedCrateDrop& drop, ICarriedCrateTransferSink& sink) : drop_(drop), sink_(sink) {}

    /// CarriedCrateDrop's removal: the crate comes off the back. A std::exception is classified by the sink
    /// (a refusal, or a failure the commit may have survived); any other exception has no definite outcome.
    CarriedCrateRemoval remove(const CarriedCrateDropRequest& request);
    /// CarriedCrateDrop's read of the outcome: the owner's inventory and whether the instance is registered.
    CarriedCrateRead reread(const CarriedCrateDropRequest& request);

    /// The crate on the back of `before` (the caller's read, which holds one)
    /// comes off the back once, then becomes a ground crate once. A
    /// lost database reply keeps its original item/allocation in the server-owned
    /// component until a coherent inventory/ownership read proves the outcome.
    std::optional<aoc::items::InventorySnapshot> lay_down(const std::string& id, const std::string& who,
                                                          const std::string& class_name,
                                                          const aoc::items::InventorySnapshot& before,
                                                          const aoc::world::CrateLanding& landing,
                                                          const std::string& via, std::string& why,
                                                          bool died = false, bool* try_again = nullptr);

    /// A carrier leaves the world (forget_connection_locked): the latest departure of a character is the one
    /// that counts. An unresolved transfer of theirs is reconciled first, and the departure waits for it.
    void depart(DepartingCarrier carrier);
    /// The departures, laid down on the crate tick, where they stood: 70 cm ahead at their facing, on the floor
    /// there by the death's rule (world::crate_floor_landing). One waits while a transfer of theirs is
    /// unresolved, or after a proven noncommit until the death retry cadence has passed.
    void drop_departed(TimePoint now);
    std::size_t departing() const { return departing_.size(); }

    /// A character dead on `views`' connection with a crate on their back has it laid on the
    /// ground where they died (the user's rule of 2026-10-04): 70 cm ahead of
    /// where the server last had them, on the floor there within
    /// world::kDeathCrateFloorReachCm of their feet (the landscape's own ground)
    /// -- a corpse in the air past a jump or in the saddle still
    /// leaves it on the ground -- else at their own height, as a living drop.
    /// The same crate and the same path as a drop (`lay_down`), so it is on the back or on the ground,
    /// never both, never neither once its outcome is known. An ambiguous save retains
    /// the original candidate in the CarriedCrateDrop until ownership is proven.
    /// Once a death (`views.death`, keyed by `died_at`): the server asks on every keepalive while
    /// they are dead, from a combat tick after the death; `reviving`, the last
    /// ask, comes from `revive_player` standing them up where they fell. A drop
    /// definitely refused leaves the crate on the back and is tried again a second
    /// later while they are still dead. An uncertain transfer is reconciled even
    /// after revival or disconnect. Nothing begins with `death_drops_crate` off.
    /// Never throws: it runs first in settle_player_death, and a crate must not keep a death from
    /// being settled (SendDead, the revive timer); unresolved transfers remain owned
    /// by the CarriedCrateDrop and are tried again independently of the death lifecycle.
    void settle_death(const DyingCarrier& dying, CrateDropViews& views, bool reviving = false);

private:
    void settle_death_unguarded(const DyingCarrier& dying, CrateDropViews& views, bool reviving);

    CarriedCrateDrop& drop_;
    ICarriedCrateTransferSink& sink_;
    std::vector<DepartingCarrier> departing_;
};

}  // namespace aoc::net
