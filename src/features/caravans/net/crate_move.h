#pragma once
// ============================================================================
//  features/caravans/net/crate_move.h
//
//  How a crate moves between a character's BACK and a vehicle's crate store, as the components that ask for it and the sink that does it say it to each other: which way, what the move did to
//  the back, and how the transaction ended. The wagon's F window (CaravanCargo, through ICaravanSink::move_crate) and Pack Crates (CratePacking, through ICratePackingSink::move_crate) are the
//  two askers; GameServer's `caravan_move_crate` is the one that does it -- ONE transaction (CharacterPersistence::store_vehicle_crates_with_goods) -- for whichever vehicle's guid it is given. A crate
//  that comes from the GROUND -- Collect Cargo (CaravanCollect, through ICaravanCollectSink::store) -- has no inventory to change: its transaction is the vehicle's rows and the crate's row of the ground.
// ============================================================================
#include "features/caravans/data/commit_outcome.h"
#include "features/caravans/data/crate_store.h"
#include "items/inventory.h"

#include <optional>
#include <string>

namespace aoc::net {

/// What a crate that went onto or off a character's back changed of its inventory, whole before and after: what the 236 of the player's own containers are derived from (StorageEventReplies),
/// which the crate store's messages for the equipment's side are made of.
struct CrateBackChange {
    aoc::items::InventorySnapshot before, after;
};

/// Which way a crate moves between the character's back and a vehicle's store: a Load takes it off the back into the store, an Unload puts it from the store onto the back.
enum class CrateWay { Load, Unload };

/// How a transaction that leaves a crate in a vehicle's store ended (CommitOutcome), and the store as the database holds it now. `ICaravanCollectSink::store` answers a crate that arrives from the ground with it -- ONE
/// transaction, CharacterPersistence::store_vehicle_crates_with_rows, whose `rows` companion takes the crate's row of item.ground_crates (#646; a crate with no row, its dropper's bags having been memory only, has none to take) --;
/// `unresolved` then means the crate may be a row of the vehicle already and still lie on the ground, and the caller must not leave it where it lies as a refusal does.
struct CrateStored : CommitOutcome {
    /// The vehicle's store as the database holds it now, which the caller's copy adopts: `next` when done, the store as it was when the transaction was refused, what was read again after an unknown outcome. Empty when the
    /// sink does not know it (a character that is not in the world): the caller's store is then left as it is. Empty too after an unresolved outcome: the copy the caller holds is not known to be the database's.
    std::optional<CrateStore> store;
};

/// How a crate's move between the back and a vehicle's store ended (`move_crate`): the transaction's outcome and the store, and what the move did to the back.
struct CrateMoved : CrateStored {
    /// done: what the move did to the back, whole before and after, for the equipment's 236. Empty when the inventory could not be read to say it: the equipment's own re-delivery has been asked for.
    std::optional<CrateBackChange> change;
};

}  // namespace aoc::net
