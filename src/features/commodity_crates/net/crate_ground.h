#pragma once
// A crate on the ground, kept in the database across a restart, a relog and its carrier going away (#646, migration 190, storage/postgres/ground_crate_store.h; the user's rule
// of 2026-11-01: "crates dont disapear, they should exist in the world, like a 12 hour timer"). CrateGround is the component: it holds what the server DECIDES about a crate's row, apart
// from the wire, the bags and the transaction themselves -- those stay in GameServer (crate_drop.inl: remove_carried_crate, finish_crate_pickup, remove_dropped_crate), each move with a
// two-line companion; ICrateGroundSink is everything CrateGround needs of the outside, so a test drives it with a recording fake and the server with a relay
// (GameServer::CrateGroundRelay, game_server.h; the bodies are at the end of region 3 of game_server.cpp).
//
// The order of the writes of a crate's three moves (LAY, PICK-UP, EXPIRY), the commit lock they take, the read-back of an outcome that is not known and the windows that are left are
// written out once, in docs/trading.md section 7, "A crate on the ground lasts"; this file holds the code of the verdicts, not a second copy of that text. The first step of each move is
// GameServer's (crate_drop.inl: remove_carried_crate, publish_carried_crate, finish_crate_pickup, remove_dropped_crate), each with a two-line companion.
// A crate whose carrier's bags live in memory only (`bags_are_memory_only`: a `!bot login` bot, game_server.cpp's TransientInventoryRepository) has no stored bags row to write the
// companion against: its crate has no row, a restart loses it as it loses its bags. A memory-only picker of a stored crate cannot run the companion `take` either
// (PostgresInventoryRepository::with_companion throws for a held transient inventory, inventory_repository.h:68): the row is deleted FIRST, in a statement of its own
// (`PickupWrite::RowFirst`, `take_row_first`), and only then is the crate placed -- a delete that fails with its row still there, or whose outcome cannot be read back, refuses the pick-up,
// so the crate stays on the ground with its row, never a stale row beside a crate on a back. A crate broken open loses its row first, too (`before_crack`): a cracked crate is emptied by
// its looter and a restart that stood it whole again from its row would loot it twice. Both are the project's choice, not a capture's.
//
// THE ROW OF A STORED CRATE IS SETTLED, never guessed (`settle_row`): a stored crate (`DroppedCrate::stored`) is a crate whose row is of its drop (`row_dropped_at`), and these two moves
// read it before they delete it. NO row of its drop = the crate in memory is STALE (the pick-up of a durable picker landed or another delete committed, and nobody told memory): the move is
// `Gone`, the crate leaves the ground and nothing cracks or is placed -- the loot of a crate that is already on somebody's back is not rolled a second time. A row there is deleted; a delete that
// threw is READ BACK as a pick-up that threw is (`after_failed_pickup`): no row of the drop any more = it committed with its answer lost, the move goes on (the caller then marks the crate
// `stored = false`); the row still there = it did not, the move is refused and the crate is as it was; a read that cannot be made = unknown, refused, and the crate stays whole in memory
// with `stored` true -- if that delete had landed, the row is gone and the crate is stale: the next break-open or memory-only pick-up reads no row and says `Gone`, a durable picker's `take`
// meets GroundCrateGone and Collect Cargo is refused, which is the window of `PickupVerdict::Unknown` (docs/trading.md section 7, known windows 2 and 4).
//
// THE ROW, both ways: `to_row` makes the row of a crate laid on the ground and `from_row` the crate (and the seconds left) of a row read back, with `row_seconds` the clock the row is
// written with. They are the one rule of what a crate keeps in its row; they sat in GameServer's relay (game_server.cpp), where no test could drive them, and are here so test_crate_ground
// does: a crate that comes back from its row is the crate that lay there, on the same expiry and with the same flags. The row's expiry is the crate's own (a killed mule's crate lies the
// mule's revive cooldown longer than a drop, `world::dropped_crate_lifetime_seconds`), and it keeps the three flags a restart must not lose: `died` and `mule_lost` (the two of
// `world::crate_is_loot` a crate with a row can have: a lost crate is refused to a picker on probation) and `mule_died` (a killed mule's). `wagon_wrecked`, the third loot flag, has no
// column: a killed wagon's crate lies with no row at all (crate_drop.inl: lay_wagon_crate).
//
// RESTORE, once at the start before any client can connect: every row is stood in the world under a NetGUID block of the same key rule a laid crate has, its memory deadline the
// steady clock plus the seconds the read says are left (the way LootPileRow's deadline is made, loot_pile_store.h:57-60), so a clock step cannot expire a crate on a running server.
// A row that cannot be stood -- an item with no creation state (`crate_rules::crate_can_be_told` refuses it), no NetGUID block left -- is left out and said; its row stays, its clock
// runs, and `load` deletes it once past. (A row whose item JSON cannot be read never gets here: the store leaves it out and says so, ground_crate_store.cpp.) A `load` that fails is
// said at error level and the start goes on without the crates, as restore_loot_piles does (loot_piles.cpp:100-104); the rows stay for the next start.
#include "storage/postgres/ground_crate_store.h"
#include "world/dropped_crates.h"

#include <chrono>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::net {

/// A crate as the sink reads its row: the crate with the fields the row keeps (the item, who dropped it, where it came to rest), the memory-only ones not set yet -- no serial, no
/// NetGUID block, no deadline -- and the seconds left on its 12 hours as of the moment it was read (0 or less for a row read after its time).
struct GroundRow {
    aoc::world::DroppedCrate crate;
    double remaining_seconds = 0;
};

class ICrateGroundSink {
public:
    virtual ~ICrateGroundSink() = default;

    /// Whether the character's bags live in memory only, with no stored bags row to write a companion transaction against: a held transient inventory (a `!bot login` bot,
    /// game_server.cpp's `bags_are_memory_only` of the ashes). Does not fail.
    virtual bool bags_are_memory_only(const std::string& char_id) = 0;
    /// Whether the failure of a transaction is KNOWN to have committed nothing (CharacterPersistence::nothing_committed). Does not fail.
    virtual bool nothing_committed(const std::exception& error) = 0;
    /// Whether the failure of a `take` is that the crate has no row (aoc::storage::pg::GroundCrateGone). Does not fail.
    virtual bool row_gone(const std::exception& error) = 0;
    /// Read the character's stored bags again and refresh memory, only after the commit gate is free. Throws when it cannot be done, and while a COMMIT is still in flight (the
    /// companion of the lay and of the pick-up holds the character's commit lock until its transaction ends), so the component keeps its unknown outcome instead of deciding over a
    /// COMMIT that may land after the read.
    virtual void resync_inventory(const std::string& char_id) = 0;
    /// The crate's row as it is stored right now (the expiry not looked at), nullopt for an id with no row. Throws when it cannot be read.
    virtual std::optional<GroundRow> find_row(const std::string& instance_id) = 0;
    /// The row of the drop `dropped_at` (DroppedCrate::row_dropped_at) of the crate gone; the row of a later drop of the same id stays. Nothing happens when no row is of that drop. Throws
    /// when it cannot be done.
    virtual void remove_row(const std::string& instance_id, int64_t dropped_at) = 0;
    /// Every row still lying there, the expired ones deleted first and not returned (GroundCrateStore::load). Throws when the table cannot be read.
    virtual std::vector<GroundRow> load_rows() = 0;
    /// The crate stood in the world, `crate.expires_at` already its deadline: a NetGUID block by the key rule a laid crate has, the crate added to the ground. False when there is no
    /// block for it (nothing is added). Throws only for an error that is not that.
    virtual bool stand(aoc::world::DroppedCrate crate) = 0;
};

/// How a pick-up writes its row, from whether the crate has one and whether the picker's bags can run the companion.
enum class PickupWrite {
    NoRow,     // the crate has no row (its dropper's bags were memory only): `place_equipped` alone
    WithTake,  // `with_companion(GroundCrateStore::take){ place_equipped }`: the row goes in the transaction that puts the crate on the back
    RowFirst,  // the picker's bags are memory only: the row deleted in a statement of its own (`take_row_first`), then `place_equipped`
};

/// What a pick-up that threw came to.
enum class PickupVerdict {
    Refused,  // nothing was committed (or the read-back found the row): the row stays, the crate is on the ground, the pick-up is refused
    Gone,     // the row was not there (GroundCrateGone): memory was stale -- the crate leaves memory, the pick-up is refused
    Landed,   // the pick-up did commit after all: the crate is on the back and its row is gone -- it leaves memory, as after a pick-up that went through
    Unknown,  // the read-back could not be made: the pick-up is refused and the crate stays in memory; the next pick-up meets GroundCrateGone if it landed
};

/// Whether a crate may be cracked open, from what its row does.
enum class CrackVerdict {
    Cracks,   // the crate has no row (it never had one) or the row of its drop is deleted (a delete that threw but committed counts): crack it, and it is memory only (`stored` false) from then on
    Refused,  // the row of its drop is still there after a failed delete, or could not be read to say: the crate stays whole, with its row
    Gone,     // the crate is stored but no row is of its drop: memory is stale (the crate was picked up, or its row was deleted) -- it leaves the ground, nothing cracks
};

/// What a memory-only picker's delete-first of a stored crate's row came to.
enum class RowFirstVerdict {
    Taken,    // the row of the drop is gone (deleted, or a delete that threw but committed): place the crate on the picker's back
    Refused,  // the row of the drop is still there after a failed delete, or could not be read to say: the pick-up is refused and the crate stays on the ground with its row
    Gone,     // the crate is stored but no row is of its drop: memory is stale -- the crate leaves the ground, nothing is placed
};

/// What `restore` did.
struct RestoreResult {
    size_t restored = 0;
    size_t left_out = 0;
    /// False when the rows could not be read at all.
    bool read = true;
};

class CrateGround {
public:
    using Clock = std::chrono::steady_clock;

    explicit CrateGround(ICrateGroundSink& sink) : sink_(sink) {}

    /// The memory deadline of a crate with `remaining_seconds` left at `now`: the steady clock plus what the row has left (zero or less: already due).
    static Clock::time_point deadline(Clock::time_point now, double remaining_seconds);

    /// The seconds the row of `crate` is written with, counted on the database's clock from the moment it is written: how long the crate lies, the very `dropped_crate_lifetime_seconds` its
    /// memory deadline is made from (a killed mule's crate, 12 hours and the mule's 10 minutes). The row's expiry is the clock that survives a restart, so it must be the crate's own.
    static double row_seconds(const aoc::world::DroppedCrate& crate, const aoc::world::CrateDropSettings& settings);

    /// The row of a crate laid on the ground: every field of the crate the table keeps. `remaining_seconds` and `dropped_at` are the store's to fill in on a read, `insert` takes the seconds
    /// (`row_seconds`) as an argument.
    static aoc::storage::pg::GroundCrateRow to_row(const aoc::world::DroppedCrate& crate);

    /// The crate of a row the store read, with the seconds its row has left: the crate with the fields the row holds, `stored` and the drop its row is (`row_dropped_at`) included; the
    /// memory-only ones (serial, NetGUID block, deadline) are not set yet.
    static GroundRow from_row(aoc::storage::pg::GroundCrateRow row);

    /// How the pick-up of a crate writes its row: `crate_stored` is whether the crate has one (DroppedCrate::stored), `picker_id` the character who takes it.
    PickupWrite pickup_write(bool crate_stored, const std::string& picker_id);

    /// A pick-up with a companion `take` threw `error`: the crate `crate_id` and the picker `picker_id`. Never throws.
    PickupVerdict after_failed_pickup(const std::exception& error, const std::string& crate_id, const std::string& picker_id);

    /// The row of `crate_id` that is of the drop `dropped_at` (DroppedCrate::row_dropped_at) deleted in a statement of its own, best effort: its time ran out in memory (`why` says
    /// so, for the log). A row of a later drop of the same id is not touched. False when it could not be done: the row then stays (past its time, which `load` deletes). Never throws.
    bool remove_row(const std::string& crate_id, int64_t dropped_at, std::string_view why);

    /// A memory-only picker (PickupWrite::RowFirst) takes a STORED crate: the row of the drop `dropped_at` is deleted BEFORE the crate is placed on their back. `Taken` when it is gone and
    /// the pick-up goes on (a delete that threw is read back: a row gone is taken, the caller's crate being `stored` false from then on if the place fails). `Refused` when the row is still
    /// there after a failed delete or the read-back cannot be made: the pick-up is refused and the crate stays on the ground with its row (a stale row beside a crate on a back would stand
    /// it a second time at the next start). `Gone` when no row is of that drop to begin with: the crate in memory is stale, nothing is deleted and nothing placed. Never throws.
    RowFirstVerdict take_row_first(const std::string& crate_id, int64_t dropped_at);

    /// A crate is about to be broken open (the crowbar's channel ended): `crate_stored` is DroppedCrate::stored, `dropped_at` its `row_dropped_at`. A cracked crate is emptied by its
    /// looter and lives on in memory only, so its row must be gone BEFORE it is marked cracked: a restart would stand it whole again from its row, and it would be looted twice. A crate with
    /// no row cracks at once; a stored one cracks when the row of its drop is deleted (a delete that threw is read back: a row gone cracks), is refused (it stays whole, with its row) when the
    /// row is still there after a failed delete or the read-back cannot be made, and is `Gone` when no row is of its drop: it was picked up or removed, and a crate that is on somebody's back
    /// is not looted again. Never throws.
    CrackVerdict before_crack(bool crate_stored, const std::string& crate_id, int64_t dropped_at);

    /// Every row still lying there, stood in the world, once at the start. Never throws.
    RestoreResult restore(Clock::time_point now);

private:
    /// What `settle_row` found of the row of a stored crate's drop.
    enum class RowSettled {
        Deleted,  // the row of the drop is gone: this delete took it, or it threw and the read-back found it gone
        Kept,     // the row is still there after a failed delete, or the read that would say could not be made
        Stale,    // no row is of the drop: the crate in memory is stale
    };
    /// What the table says of the row of the drop `dropped_at` of `crate_id` right now (`find_row`, the drop's token compared).
    enum class RowOfDrop { There, NotThere, Unreadable };
    RowOfDrop row_of_drop(const std::string& crate_id, int64_t dropped_at, std::string_view what);

    /// The row of a STORED crate's drop out of the table before the crate moves on (a break-open, a memory-only picker's pick-up): read, deleted, and a delete that threw read back. `what` is
    /// for the log.
    RowSettled settle_row(const std::string& crate_id, int64_t dropped_at, std::string_view what);

    /// The delete of the row of the drop `dropped_at` in a statement of its own: false when it threw. `why` and `then` (what stays true of the row) are for the log.
    bool delete_row(const std::string& crate_id, int64_t dropped_at, std::string_view why, std::string_view then);

    /// A pick-up's read-back: the bags read again, then the row; false when either could not be done.
    bool read_back(const std::string& char_id, const std::string& crate_id, std::optional<GroundRow>& row);

    ICrateGroundSink& sink_;
};

}  // namespace aoc::net
