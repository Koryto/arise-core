#pragma once
// What a killed player's death does to their bags, once a death (docs/player-death-ashes.md, rules R1 and R3-R10; the project owner's rules:
// "25% of the players mats are destroy and the other 25% are let in the pile of ashes. They keep the other 50% when they respawn. They can go back and get
// the other 25% from their pile of ashes"; Glint matches mats by default: 25% destroyed via AOC_GLINT_DEATH_DESTROY_PERCENT, 25% dropped into the ash pile
// via AOC_GLINT_DEATH_DROP_PERCENT, and 50% kept in bags; a corrupted player's items dropped). PlayerAshes is the component: it decides
// WHEN (once a death, a combat tick after it, retried a second later when it could not be made) and WHAT (players::plan_death_loss over the bags, the pile
// built from it); IPlayerAshesSink is everything it needs of the outside, so a test drives it with a recording fake and the server with a relay
// (GameServer::PlayerAshesRelay, game_server.h).
//
// The order of the writes, which is the rule of this file (the way CarriedCrateTransfer::lay_down, features/inventory/net/carried_crate_transfer.h, orders its own):
//   1. read the stored bags and plan the loss -- nothing changes;
//   2. mint the pile's id -- ONCE a death: a try that is made again plans the same death again under the same id;
//   3. `store`: ONE transaction -- the stacks taken, the Glint change made, the worn items handed over, the pile's row and its items written (LootPileStore::insert_new, the companion of the
//      inventory save: PostgresInventoryRepository::with_companion) -- or nothing at all;
//   4. COMMIT -- `store` returning is the commit;
//   5. only then: the bags in memory synced (`sync_inventory`), the death marked settled, the pile put in the world (`register_pile`), the 236 Remove of each
//      item that left the bags sent (`tell_removed`, docs/gathering-wire.md:694-700); the pile opens to everyone in range from the pile tick that follows.
// A failure that is KNOWN to have committed nothing (`nothing_committed`: the server's verdict, a refusal before any statement) moves nothing, sends nothing and
// registers nothing, and is tried again a second later. A failure that is not (a connection that died around the COMMIT: its acknowledgement may be all that was lost)
// is an unknown outcome, kept on a list of its own -- not in the death's entry, which the character's next death replaces, nor in any connection: the character's bags are
// read again (`resync_inventory`) and the pile's row looked for (`stored_pile`; with no row to look for, the held quantities of the stacks the write took are compared
// with what they were). Found: the death is settled and step 5 is made from what is stored. Not found: nothing was stored (yet), and the death is tried again under the
// same pile id. A read-back that cannot be made keeps the unknown outcome.
// A COMMIT can land after a read-back that found nothing, so two guards keep it from being charged a second time: the pile's row is INSERTED, and an insert over an id that has
// a row (`pile_already_stored`) is an earlier try that committed after all -- the death is settled from that row, never planned again over it; and a write with no row to look
// for is read back twice (the second time on the next try or the next pass) before it is planned again.
// `read_back_unknown`, from the pile tick (GameServer::tick_loot_piles) beside `retry_registrations`, reads every unknown outcome back each second whether the character is
// still dead, revived, alive on another connection or gone, so a committed pile is always put in the world and the bags synced if they are on a connection; a try made while
// the character is dead reads it back too, at once, before it plans anything.
// A crash after the commit is the pile row's job: restore_loot_piles puts it back. A pile that could not be put in the world (step 5's `register_pile`) is not
// forgotten: `retry_registrations` tries it again until it stands or its hour is over. No item write at all (nothing to lose, or a pile of nothing) is no
// transaction. A pile with no items is drawn but cannot be interacted with (R8): it is open-only, in memory, with no row (PlayerPile::stored).
// A death can be made to cost nothing (`exempt`: General_Unstuck's hit, a GM's kill; docs/player-death-ashes.md "Deaths that cost nothing"): told before its first ask, it is settled by that
// ask with no bags read, no tier asked, nothing written and no pile, and it belongs to that death alone.
// A character whose bags live in memory only (`bags_are_memory_only`: a `!bot login` bot) has no stored row to write against, and the companion write of the pile would throw after
// memory had changed (PostgresInventoryRepository::with_companion): its death takes nothing of the bags, makes no `store` and no retry, and still draws the open-only pile
// (docs/player-death-ashes.md, "A character whose bags are memory only").
// The Glint change is new stacks and needs room; a death never waits for room (docs/player-death-ashes.md R3, emulator policy): when `change_fits` says the change
// would not fit, the payment that gives nothing back is taken instead (death_loss.h `glint_exact`), scaling the piled Glint to at most what was taken.
#include "features/players/data/death_loss.h"
#include "features/pvp/data/corruption_rules.h"
#include "features/players/net/player_pile.h"
#include "items/creature_loot.h"
#include "items/inventory.h"
#include "items/inventory_session.h"
#include "world/death_crate_ledger.h"
#include "world/loot_pile.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::net {

/// How far under the body a killed player's pile opens: "a PlayerLootPile_C opens 98.2 cm under the body, no loot" (docs/abilities.md:8734, the guard capture's
/// death), measured from the pawn's reported location, the capsule's middle.
inline constexpr double kAshesBelowBodyCm = 98.2;

/// The dead character, as the component asks about them (GameServer::settle_player_ashes asks for the dead alone). `body` is where the server last had them (x, y, z in cm, the capsule's middle) and `yaw_deg` their heading.
/// `airborne`: the body was in the air when it died -- its newest move was in MOVE_Falling (a jump or a drop), not on a ship's deck -- so its pile is laid on the floor
/// under it rather than where it hung (#1309, docs/player-death-ashes.md "Where the pile stands").
struct AshesDeath {
    std::string char_id;
    std::string name;
    std::string class_name;
    std::chrono::steady_clock::time_point died_at{};
    std::optional<std::array<double, 3>> body;
    double yaw_deg = 0;
    bool airborne = false;
};

/// A pile as the sink is given it: its id (the primary key of its row, `random_item_instance_id()` text), the pile, and where it stands -- z already the 98.2 cm under the
/// body, or the floor under it for a body that died in the air.
struct AshesPile {
    std::string id;
    aoc::world::LootPile pile;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
};

/// The one write: what `store` does in a single transaction.
struct AshesWrite {
    std::string char_id;
    std::string class_name;
    uint32_t backpack_capacity = 0;
    /// Stacks taken from, each instance named once: the destroyed shares, the pile's shares and the Glint taken.
    std::vector<aoc::items::InventorySession::Take> takes;
    /// Worn items handed over whole, by instance id: a corrupted drop of worn gear.
    std::vector<std::string> given_up;
    /// The Glint change that comes back, new stacks (world::plan_glint_payment).
    std::vector<aoc::items::RolledItem> change;
    /// The pile's row, written in the same transaction: present only when the pile has items (PlayerPile::stored).
    std::optional<AshesPile> pile;
};

class IPlayerAshesSink {
public:
    virtual ~IPlayerAshesSink() = default;

    /// The character's stored bags, nullopt for one that has none stored (they have nothing to lose). Throws when they cannot be read.
    virtual std::optional<aoc::items::InventorySnapshot> inventory_of(const std::string& char_id) = 0;
    /// Whether the character's bags live in memory only, with no stored bags row to write a transaction against: a held transient inventory, the bags of a `!bot login` bot
    /// (game_server.cpp:2098, "no character row to save an inventory against"). Such a death pays nothing and writes nothing, and still draws its open-only pile. Does not fail.
    virtual bool bags_are_memory_only(const std::string& char_id) = 0;
    /// The character's Corruption_Tier right now. Asked once a death, on the first ask, before the death takes the Corruption off. Does not fail: a Corruption that cannot be
    /// turned into a tier (a stat design without the curve) is tier 0 and says so in the log, because a design that is broken for good must not keep the Corruption on for good.
    /// A sink that throws anyway makes the ask a failed one (`settle` never throws), and nothing is latched.
    virtual uint8_t corruption_tier(const std::string& char_id) = 0;
    /// The entries a death of a character of `corruption_tier` drops to the pile: the range of the loaded stat design (pvp::corruption_rules::item_drop_range). Asked with the
    /// tier the death latched. Does not fail: a design without the curves drops none and says so in the log, as the tier read does for its own.
    virtual aoc::pvp::corruption_rules::ItemDropRange corrupted_drop(uint8_t corruption_tier) = 0;
    virtual const std::vector<aoc::items::GlintTier>& glint_tiers() = 0;
    /// Percentage (0-100) of held Glint destroyed on death (AOC_GLINT_DEATH_DESTROY_PERCENT).
    virtual uint32_t glint_destroy_percent() = 0;
    /// Percentage (0-100, clamped to 100 - destroy) of held Glint dropped into the ash pile on death (AOC_GLINT_DEATH_DROP_PERCENT).
    virtual uint32_t glint_drop_percent() = 0;
    /// What the loss rules need to know of one item (players::death_item_traits over the item catalog).
    virtual aoc::players::DeathItemTraits traits_of(const aoc::items::ItemInstance& item) = 0;
    /// Max durability of an item instance (0 when non-durable), used to price the Corrupted-drop durability sink.
    virtual float max_durability_of(const aoc::items::ItemInstance&) { return 0.0f; }
    /// The account id owning `char_id` (empty when unknown), used to tag Corrupted death drops against return laundering.
    virtual std::string account_of(const std::string&) { return {}; }
    /// A fresh id: the pile's, a part split off a stack, and each Glint tier stack dropped into the pile.
    virtual std::string new_id() = 0;
    /// The floor a pile laid at (x, y, z_cm) in the open falls onto: the first floor at or under z_cm, however far down. Nothing where none is known under it -- no ground
    /// data there, or the point inside a solid or under the landscape -- and the pile then stays at z_cm. Asked only for a body that died in the air. Does not fail.
    virtual std::optional<double> floor_under(double x_cm, double y_cm, double z_cm) = 0;

    /// Whether `store(write)` would find room for `write.change` once the takes and hand-overs are made. Asked only of a write that has change, and stores nothing.
    /// False when it would throw for want of room, or for any other reason a dry run finds.
    virtual bool change_fits(const AshesWrite& write) = 0;

    /// The one transaction. Returns the stored bags after it -- its return is the commit. Throws when it could not be made. What the throw says of the commit is
    /// `nothing_committed`'s: a failure it calls a rollback stored nothing; any other may have stored all of it (a lost acknowledgement), and is read back.
    virtual aoc::items::InventorySnapshot store(const AshesWrite& write) = 0;
    /// Whether the failure of `store` is KNOWN to have committed nothing (CharacterPersistence::nothing_committed).
    virtual bool nothing_committed(const std::exception& error) = 0;
    /// Whether the failure of `store` is that the pile's id already has a row (aoc::storage::pg::LootPileExists): an earlier try of this death committed after all, its answer
    /// lost and its read-back early. The transaction was taken back whole; the death is settled from that row. Asked only of a write that has a pile.
    virtual bool pile_already_stored(const std::exception& error) = 0;
    /// Read the stored bags only after the store's commit gate is free, then refresh memory. A pending transaction throws so the component keeps its
    /// unknown outcome instead of replanning over a COMMIT still in flight. The production sink uses the inventory repository's advisory transaction lock.
    virtual void resync_inventory(const std::string& char_id) = 0;
    /// The pile as its row stores it now, nullopt for an id with no row (never written, rolled back, or past its hour). Throws when it cannot be read.
    virtual std::optional<AshesPile> stored_pile(const std::string& id) = 0;

    // ---- Only after the commit; none of them can undo it ----
    /// The bags in memory (equipment, appearance) follow the stored ones.
    virtual void sync_inventory(const std::string& char_id, const aoc::items::InventorySnapshot& after) = 0;
    /// How long a killed player's pile stands, in seconds (AOC_PLAYER_PILE_SECONDS), from the commit that wrote it.
    virtual double pile_lifetime_seconds() = 0;
    /// The pile put in the world for `remaining_seconds` (its lifetime less the time since its commit). False when it could not be: it is tried again (`retry_registrations`).
    virtual bool register_pile(const AshesPile& pile, double remaining_seconds) = 0;
    /// A new pile of `char_id`'s is committed: every OTHER Player pile of theirs (`keep_id` is the new one) is despawned -- closed on every connection watching it, forgotten by the
    /// world so its items can no longer be taken, and its rows deleted. Only the newest death's pile stands (issue #900: in retail a second death cancels out the first pile).
    /// Never throws: a row that could not be deleted is logged, the pile is gone from the world either way.
    virtual void retire_earlier_piles(const std::string& char_id, const std::string& keep_id) = 0;
    /// The 236s of what changed in the bags, to the dead player: a Remove for each item that left them (a stack that lost a share too), an Add for a new
    /// stack of Glint change. No toast.
    virtual void tell_removed(const std::string& char_id, const aoc::items::InventorySnapshot& before,
                              const aoc::items::InventorySnapshot& after) = 0;
};

enum class AshesOutcome {
    Settled,  // this death was settled before
    Exempt,   // this death costs nothing (`exempt`): settled at this ask, with no bags read, nothing written and no pile
    Waiting,  // too soon after the death, or a failed attempt's retry is not due yet
    Laid,     // the death is settled now: the pile is committed (with items, or open-only), and put in the world now or by `retry_registrations`
    Failed,   // could not be made; nothing moved (or, after an unknown outcome, it is read back first); tried again a second later
};

class PlayerAshes {
public:
    using Clock = std::chrono::steady_clock;

    /// `seed` seeds the dice of a corrupted player's drop (players::plan_death_loss).
    PlayerAshes(IPlayerAshesSink& sink, uint64_t seed) : sink_(sink), dice_(seed) {}

    /// One ask for a character that may have died. Once a death, keyed by the character's id and `died_at`: the first ask of a death latches their
    /// Corruption_Tier and where they lie (so a retry, or a settle that comes after the Corruption is gone, uses what the death found), and an ask
    /// after the death is settled does nothing -- a reconnect cannot replay it. `reviving`: the character is about to be stood up in place, the last
    /// chance this death has; neither the settle delay nor a pending retry holds it back then. Never throws.
    AshesOutcome settle(const AshesDeath& death, Clock::time_point now, bool reviving = false);

    /// The death `died_at` of `char_id` costs nothing: a GM's kill (`player.kill`, docs/player-death-ashes.md "Deaths that cost nothing", emulator policy). It is told BEFORE
    /// the death's first ask, which reads it once: that ask settles the death without reading the bags, asking the tier, writing or laying a pile. Per death: the character's next
    /// death is asked as any other. True when the death is exempt; false when it was asked about already or marked drop-all (a pile may be laid or on its way, and an exemption cannot give it back).
    /// Never throws.
    bool exempt(const std::string& char_id, const std::string& name, Clock::time_point died_at);

    /// Marks the death `died_at` of `char_id` as a General_Unstuck death: 100% of crafting materials drop into the ash pile (0% destroyed, 0% kept), while Glint (R3)
    /// and corrupted drops (R5) follow normal death rules. Must be called before the death's first `settle` ask; returns false if that death was already asked about or exempt.
    /// Never throws.
    bool mark_drop_all_materials(const std::string& char_id, const std::string& name, Clock::time_point died_at);

    /// The stores whose outcome is not known, read back (a second after each read that could not be made or found nothing, until each is found or given up after the
    /// pile's lifetime). Called from the pile tick (GameServer::tick_loot_piles), whether or not the character is dead, online or alive: a store found committed settles its
    /// death, syncs the bags if the character is on a connection and puts the pile in the world. Never throws.
    void read_back_unknown(Clock::time_point now);

    /// The piles that are committed and not yet in the world, tried again a second after each failure until each stands or its hour is over. Called from the pile
    /// tick (GameServer::tick_loot_piles). Never throws.
    void retry_registrations(Clock::time_point now);

private:
    /// A store whose outcome is not known: the character it belongs to, the stacks it took, the bags as they were (what the Removes of a commit that lands late are told from) and
    /// the pile as planned (put in the world when its row is not there to read). Kept in `unknown_`, apart from the death's entry: the character's next death replaces that, and the
    /// store is still to be found.
    struct Unknown {
        std::string char_id;
        std::string name;
        Clock::time_point died_at{};   // the death it belongs to
        Clock::time_point started{};   // original pile lifetime; a pending COMMIT remains fenced after it expires
        Clock::time_point next_try{};  // the pass reads it back again no sooner
        bool has_row = false;          // the write had a pile row to look for
        std::vector<aoc::items::InventorySession::Take> takes;  // what the write took: with no row to look for, the quantities held of these say whether it landed
        aoc::items::InventorySnapshot before;
        AshesPile pile;
        int nothing_found = 0;         // reads that found no sign of the write
    };
    enum class ReadBack {
        Committed,  // the store landed; step 5 is made from what is stored
        Nothing,    // no sign of it: nothing was stored (as far as the guards go), the death may be planned again
        Held,       // not told yet: the read could not be made, or a write with no row has found nothing only once
    };
    struct Entry {
        Clock::time_point died_at{};
        uint8_t tier = 0;
        std::string name;
        std::optional<std::array<double, 3>> body;
        double yaw_deg = 0;
        bool airborne = false;             // latched with `body`: the body died in the air
        std::string pile_id;               // minted on the first try and kept by every later one: a death has ONE pile
        bool exempt = false;               // this death costs nothing (`exempt`): set before the first ask, read at it
        bool drop_all_materials = false;   // General_Unstuck: 100% of crafting materials drop to the ash pile (0% destroyed, 0% kept)
        bool tier_latched = false;         // whether `tier` was read from `sink_.corruption_tier` on the first settle ask
        aoc::world::DeathCrateLedger ledger;  // the same account of a death's settle as the crate's: once, a combat tick after, a retry a second later
    };
    /// A committed pile that is not in the world yet. Kept apart from the death's entry: the next death of the same character replaces that.
    struct Unregistered {
        std::string name;
        AshesPile pile;
        Clock::time_point laid_at{};
        Clock::time_point next_try{};
        int failures = 0;
    };

    AshesOutcome lay(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving);
    AshesOutcome fail(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving, const std::string& why);
    /// A store of `death` ended with an outcome that is not known: it goes on the list, is read back at once, and the death is Laid when it is found committed, Failed
    /// otherwise (a read-back that is still held, or that found nothing: tried again a second later).
    AshesOutcome keep_unknown(const AshesDeath& death, Entry& entry, Clock::time_point now, bool reviving, const AshesWrite& write,
                              const aoc::items::InventorySnapshot& bags, const AshesPile& pile, const std::string& why);
    /// One read of `unknown`: the bags read again from the database, then the pile's row looked for (or, with no row, the stacks the write took compared with what they were).
    /// Step 5 is made when it is found committed. Never throws; the list is the caller's.
    ReadBack read_back(Unknown& unknown, Clock::time_point now);
    /// The unknown outcome of the death `died_at` of `char_id`, if it has one on the list.
    std::vector<Unknown>::iterator find_unknown(const std::string& char_id, Clock::time_point died_at);
    /// That death's store has committed under a try of its own: no earlier unknown outcome of it is left to find.
    void drop_unknown(const std::string& char_id, Clock::time_point died_at);
    /// The death `died_at` of `char_id` is settled if it is still the character's current one: its ledger takes it, so no later ask plans it again.
    void mark_settled(const std::string& char_id, Clock::time_point died_at);
    /// Step 5: after the commit; each part is its own, so one that fails does not keep the rest from running.
    void after_commit(const std::string& char_id, const std::string& name, Clock::time_point died_at, Clock::time_point now, const aoc::items::InventorySnapshot& before,
                      const aoc::items::InventorySnapshot& after, bool item_write, const AshesPile& pile);
    /// One try to put a committed pile in the world. True when it is done with (standing, or expired). Never throws.
    bool register_laid(Unregistered& laid, Clock::time_point now);

    IPlayerAshesSink& sink_;
    std::mt19937_64 dice_;
    std::map<std::string, Entry> deaths_;
    std::vector<Unregistered> unregistered_;
    std::vector<Unknown> unknown_;  // kept until fenced read-back resolves the outcome, even beyond the pile's lifetime
};

}  // namespace aoc::net
