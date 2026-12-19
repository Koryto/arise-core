#pragma once
// ============================================================================
//  features/caravans/net/wagon_cargo_drop.h
//
//  The crates of a KILLED wagon (docs/caravans-kill.md): every crate in its store is laid on the ground round it, and then -- not before -- the wagon's row becomes Destroyed and its crates
//  leave the database in the same commit (CharacterPersistence::destroy_vehicle). This component is the ORDER and the RULE of that: which answer of the transaction does what to the crates, and how a try
//  that did not settle is tried again without laying a crate twice. It holds nothing of the server -- no GameServer, no ground, no database: the three things it asks are IWagonCargoSink's, and the wagon is handed in
//  whole -- so that a test drives every branch and GameServer is a thin relay (net/game_server/crate_drop.inl `drop_wagon_cargo`, game_server.h `WagonCargoRelay`). CaravanService calls it from
//  `ICaravanDamageSink::crates_down` (features/caravans/net/caravan_damage.h), through ICaravanSink::drop_wagon_cargo, with `client_mu_` held.
//
//  THE ORDER, as a crate mule's (world/mule_cargo_drop.h, docs/trading.md 4.6: a crate is in one place, never in none):
//    1. each crate aboard is laid on the ground first -- in memory only, as every crate on the ground is, with a non-empty `came_from` --; nothing stored changes. A server stopped here finds every crate in its
//       row, and the wagon stands again with them (its Health is memory only);
//    2. then the one transaction: Active -> Destroyed, the crates' rows deleted. A server stopped just after it has lost the crates on the ground (a restart loses any crate on the ground, 600 s anyway): the commit
//       is the point of no return, and what lay on the ground until then is the only copy.
//  The owner may be OFFLINE at the kill: the transaction is keyed by the owner's character id alone (`WagonCargo::character`), never by a connection, and no step here asks for a login.
//
//  WHAT THE TRANSACTION'S ANSWER DOES TO THE CRATES (CommitOutcome, character_persistence.h `destroy_vehicle`), each crate ending in exactly ONE place:
//    done                      the row is Destroyed and no row holds a crate (also a Destroyed row found by a retry, which runs nothing again): the crates STAY on the ground, their only place.      -> Done
//    healed, the vehicle gone  the outcome was unknown, the row was read again and is not in the database, its crates went with it: nothing is left to write and the ground is their one place, as after `done`.    -> Done
//    healed, not done          the outcome was unknown and the row, read again, is still Active: the destroy did not happen, the crates are in the row AND on the ground until a try settles.   -> Retry
//    unresolved                unknown and the database cannot be read: the row may be Destroyed already. Retrying `destroy_vehicle` is safe (a Destroyed row answers `done`).                  -> Retry
//    refused                   the STORE's definite no (`CommitOutcome::refused`, its VehicleWriteRefused: the row is not Active, not a caravan, not the character's): every crate is still in its row -- so they COME  -> Refused
//                              OFF the ground, and no try will change the answer.
//    none of these             the SERVER rolled the transaction back (a deadlock, 40P01; a full disk, 53100; any SQLSTATE but the connection classes): nothing was stored and the row is as it was, so the crates  -> RolledBack
//                              COME OFF the ground as after a refusal -- but the answer is not final, the same destruction may commit the next time. Unless an EARLIER try of this vehicle is undecided: its commit  -> Retry
//                              may have landed, the ground may hold the only copy of its crates, and nothing is lifted.
//  A crate that cannot be laid (no creation state, no NetGUID block) stops the whole drop BEFORE the transaction, which would delete its row: the crates laid by this call come off again and the answer is Refused
//  -- Retry when an earlier try had left its crates down with an unknown commit, since those are not touched. Nothing is committed in either case.
//  ONLY THE STORE'S NO IS FINAL. A Refused whose transaction RAN (`Result::transaction_ran`) is the store's definite no and no try will change it; CaravanService ends that death with no crates on the ground and the crates
//  kept in their row. Everything else asks again `CaravanDamage::kRetrySeconds` later with the wagon still dead (docs/caravans-kill.md, "What the death does"): Retry (unknown commit, crates stay down), RolledBack (the
//  server's rollback, the crates were lifted: the next try lays them again, each at most once at a time) and a Refused whose transaction did NOT run (a crate could not be laid, or the owner has no character id: the
//  database was never asked, and a later try may lay the crate). `transaction_ran` is true for Done, Retry, RolledBack and the store's Refused, false for the two refusals before the transaction -- and for a lay failure
//  after an undecided try, which is a Retry that asked the database nothing.
//
//  THE RETRY RULE (`drop` again for the same vehicle after Retry; `crates_down` is asked again `CaravanDamage::kRetrySeconds` later while the wagon stays dead): the component keeps, per vehicle, the crates
//  an undecided try laid. A crate on that list is NEVER laid again -- not when it lies there still (it would lie twice) and not when it does not (a player has picked it up in the meantime, which the database allows
//  only once the row no longer holds it; laying it again would put it on the ground and in a backpack at once) -- and a retry goes straight on with the transaction. The list ends with the answer: Done, Refused
//  and RolledBack forget the vehicle, the last two after lifting every crate on it (by the serial the ground gave it; one that is gone already is nothing to lift). Memory only, like the crates themselves.
//
//  SERVER CHOICES, not findings: "all crates aboard fall" (docs/caravans-rules.md:422 holds one crate per kill, with one aboard); the spot of each crate is world/mule_cargo_drop.h's `wagon_crate_spot`; break open stays
//  not built. The wagon's own memory -- the service's copy of its store, the container the owner's client holds -- is the CALLER's: this component and the persistence's list (which `destroy_vehicle` brings to the
//  database's answer) are all it touches.
// ============================================================================
#include "features/caravans/data/commit_outcome.h"
#include "features/caravans/data/crate_store.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::net {

/// A killed wagon and what it holds, as the caller has it. Every field is the caller's to fill from the wagon: the service knows its owner's guid, its row's vehicle guid, its store and where it stands.
struct WagonCargo {
    /// The owner's CHARACTER ID, the key of every step (CaravanTurnInCharacter's: the connection's when it is connected, else the guid's hex). Empty is no owner: nothing is done.
    std::string character;
    std::string owner_name;      // for the log and for the crate on the ground ("dropped by")
    std::string vehicle_guid;    // the wagon's row
    CrateStore aboard;           // what its store holds: the crates, by slot
    std::array<double, 3> at{};  // where the wagon stands, cm (the actor's location, taken as its ground)
    double facing_deg = 0;
};

class IWagonCargoSink {
public:
    virtual ~IWagonCargoSink() = default;

    /// Lays the crate in slot `slot` of `wagon.aboard` on the ground round the wagon, as the item it was and with a `came_from` that says where. The serial the ground gave it; nothing, with `why`, when it cannot be laid
    /// (it then lies nowhere). May throw: the component takes every crate laid before it off again. Nothing stored changes.
    virtual std::optional<uint64_t> lay(const WagonCargo& wagon, size_t slot, std::string& why) = 0;
    /// Takes a crate off the ground again, closed on every connection that has it. A serial that is not on the ground (picked up, expired) is nothing.
    virtual void lift(uint64_t serial, const std::string& why) = 0;
    /// The transaction (CharacterPersistence::destroy_vehicle): for `wagon.character` and `wagon.vehicle_guid`, whether the owner is connected or not. Never throws for a failure of the transaction.
    virtual CommitOutcome destroy(const WagonCargo& wagon) = 0;
};

class WagonCargoDrop {
public:
    /// The text `destroy_vehicle` answers with when the row, read again after an unknown outcome, is not in the database (character_persistence.cpp): what tells "gone, its crates with it" from "still Active".
    /// test_wagon_cargo_drop pins that the persistence still says it.
    static constexpr std::string_view kVehicleGone = "the vehicle is gone from the database";

    enum class End : uint8_t {
        Done,      // the crates are down for good (the ground is their one place): the failure tick may go on
        Retry,     // not settled, the crates stay down: ask again, the next try lays nothing twice
        Refused,   // the store's definite no (transaction_ran) or a refusal before the transaction (not): nothing was destroyed and no crate lies on the ground, the crates are in the row
        RolledBack,   // the server rolled the transaction back: nothing was destroyed and no crate lies on the ground, the crates are in the row -- and the same drop may succeed, so it is asked again
    };
    struct Result {
        End end = End::Refused;
        size_t laid = 0;     // crates this call laid
        size_t kept = 0;     // crates an earlier try laid, not laid again
        size_t lifted = 0;   // crates this call took off the ground
        CommitOutcome outcome;   // the transaction's answer; all false when it did not run
        bool transaction_ran = false;   // `sink.destroy` was called (whatever it answered, or threw): false for a refusal before it -- a crate that could not be laid, an owner with no character id
        std::string why;     // what stopped it, for the log; empty on Done
    };

    explicit WagonCargoDrop(IWagonCargoSink& sink) : sink_(sink) {}

    /// Lays every crate aboard that no earlier try laid, then runs the transaction, and answers as the header says. An empty wagon lays nothing and the transaction still runs. A wagon with no character is Refused and
    /// nothing is asked of the sink.
    Result drop(const WagonCargo& wagon);

    /// The wagon goes some other way (cleared, torn down) while a try is undecided: its list is let go of. The crates stay where they lie. False for a vehicle with none.
    bool forget(const std::string& vehicle_guid);

    /// How many vehicles have crates down with an unknown commit.
    size_t undecided() const { return down_.size(); }

private:
    struct Down {
        std::string crate;     // the instance id
        uint64_t serial = 0;   // the ground's number for it
    };
    static bool has(const std::vector<Down>& down, const std::string& crate);

    IWagonCargoSink& sink_;
    std::map<std::string, std::vector<Down>> down_;   // by the wagon's vehicle guid
};

}  // namespace aoc::net
