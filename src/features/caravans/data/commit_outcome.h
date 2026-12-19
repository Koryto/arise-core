#pragma once
// ============================================================================
//  features/caravans/data/commit_outcome.h
//
//  How a transaction on a stabled vehicle's rows ended, and what its caller may believe afterwards: the one answer of a turn-in (CharacterPersistence::turn_in_vehicle) and of every crate that is stored,
//  loaded, unloaded or packed (store_vehicle_crates_with_goods / _with_rows), and so of the sinks that hand it on (ICaravanTurnInSink::TurnedIn, CrateStored, CrateMoved, ICratePackingSink::Packed).
//  The reviewer review CR4a/CR4b of the caravans, docs/caravans.md: an unknown outcome is healed once, and one that cannot be healed is neither a commit nor a refusal.
// ============================================================================
#include <string>

namespace aoc::net {

struct CommitOutcome {
    /// The transaction committed and the rows are what the caller asked for -- also when its outcome was unknown and the database, read again, says they are. Nothing has been told to the client.
    bool done = false;
    /// The outcome was UNKNOWN (an exception that does not say whether the COMMIT landed: the connection died around it) and what the database holds was READ AGAIN, once: `done` is then what it says, not what the
    /// exception looked like.
    bool healed = false;
    /// The outcome was UNKNOWN and the database could not be read again either (the reviewer review CR4b): nothing says whether the COMMIT landed. `done` is false and `healed` is false -- what a DEFINITE refusal answers --
    /// and this is the only thing that tells the two apart: the rows may be what the caller asked for already. Memory holds nothing of the character's vehicles (`vehicles_restored` is false, every write of them is
    /// refused) until they are read again (the next login's restore): a caller that holds a copy of anything the transaction may have changed -- the wagon's store, a crate on the ground, the warehouse's open window -- must
    /// not go on with it as it was.
    bool unresolved = false;
    /// A DEFINITE REFUSAL OF THE STORE, and only that: the store's own VehicleWriteRefused (the vehicle is not the character's, not a caravan, not in the state the write needs) -- set by `CharacterPersistence::destroy_vehicle`,
    /// the one writer whose caller tells it from a rollback, and which no try will change while the row is what it is. A rollback by the SERVER (a deadlock, 40P01; a full disk, 53100; any other SQLSTATE) is not this: it left
    /// `done`, `healed`, `unresolved` and `refused` all false, nothing was stored, and the same transaction may well succeed the next time.
    bool refused = false;
    /// Not done: what stopped it.
    std::string why;
};

}  // namespace aoc::net
