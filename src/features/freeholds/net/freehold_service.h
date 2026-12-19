#pragma once
// Who owns which freehold estate, as this server keeps it and every client is told it (protocol notes,
// `EstateIDToOwnerGuid`): the owners loaded from the store and reconciled with it, the map a connection is sent when its
// GameState channel opens, the purchase, a game master's gift and removal, and `!freehold`, which shows the estates and does
// those.
//
// EstateOwnerCodec (features/freeholds/wire/estate_owner_codec.h) writes the field; this service decides what it holds and
// who is sent what. It never touches a socket or a database: the store is an IFreeholdRepository
// (storage/freehold_repository.h, implemented by features/freeholds/storage/freehold_store.h), and the catalog, the
// connections, the characters, the node, the wallet and the sends go through IFreeholdSink, which GameServer implements
// with a private nested relay, the way NodeLevelService reaches INodeLevelSink (features/nodes/net/node_level_service.h).
//
// What goes on the wire. An item is the estate's ReplicationID, its record id and the owner's FGuid. What the map's Value
// names is not in the one capture, where it is the zero FGuid in all 244 items; retail's FFreeholdEstateRuntime holds an
// OwningAccountGuid and an OwningCharacterGuid (client type layout). This server sends the owner
// CHARACTER's guid, which is its stored id read as the 32 hex digits it is (CharacterGuidCodec::parse). An id that is not
// a guid goes out as the zero FGuid, "nobody", with a warning -- never a made-up one. A removal is the same item with the
// zero FGuid. Every change is one item written whole under its own ReplicationID, the array key one on against the key the
// connection holds -- the shape NodeLevels::change_records gives the node table; a send that fails zeroes the connection's
// key (ClientState::freehold_owner_key), which keeps it out of every later change until its next world entry sends the
// whole map again.
//
// The purchase. Retail's dialogue (DialogueDef 6064632757113520147, Freehold_Purchase_Dialog) refuses in an order, and so
// does this, with a distinct server-only reason for every refusal (freehold_purchase_result.h):
//   a  the estate is not one of the catalog's, or has no box                   -> Unavailable
//   b  the buyer's character owns this estate                                  -> CharacterAlreadyOwns
//   c  another character owns it                                               -> Unavailable
//   d  the buyer's character owns another estate                               -> CharacterAlreadyOwns
//      another character of the buyer's account does (the shared dev account is exempt) -> AccountAlreadyOwns
//   e  the node whose zone holds the spot is below Village                     -> Unavailable
//      the level of that node is not known (the sink has not loaded it)        -> ServiceFailure
//   f  the character is below level 20                                         -> Unavailable
//   g  the wallet was not read this session, or the price is unreadable        -> ServiceFailure
//      (the sink gives none, or gold that is not a whole number from one up to what int64 copper holds)
//      the wallet cannot pay                                                   -> InsufficientFunds
//   h  the store checks b-d and the funds again in its transaction             -> Success, or DatabaseFailure when it fails
// The spot of e is where the buyer stands for purchase_at and the middle of the estate's box for a purchase by estate. The
// service knows nothing of zones: the sink answers "the level of the node at (x, y, z)". A gift skips e, f and g and takes
// no price, and may name an estate with no box; a removal gives nothing back.
//
// Store first, cache after, then the change. The owners cache is PER PROCESS (see `owners_`); the database is what keeps
// two processes honest. The cache is also what every holder of the map was last told, so it is never thrown away: it is
// RECONCILED with the store (reconcile) -- the rows are read again, every estate whose owner differs is sent to the holders as
// a change, and the fresh rows replace the copy. That happens
//   * before an ownership refusal (rules b to d) stands: a refusal the cached copy would make is made only if the rows read
//     now say it too, so an owner that vanished behind this process (another process removed it, the lobby deleted the
//     character and the row went with it) frees its estate, its character and its account at once, and the holders hear it;
//   * after a write the store failed: the commit may have landed before the connection was lost, so the rows are read again,
//     the holders are told whatever they show, and the reply says what they show -- or, when they cannot be read either, that
//     the outcome is not known;
//   * on the next use after the store reported a conflict (the copy is known to be behind), and on the next use after a
//     failed write whose re-read failed too (the copy is then marked behind as well).
// Between those points the copy is not checked: a read-only command, and the map a world entry is sent, show what the copy
// holds, which can be an owner that vanished in another process until a refusal or a failed write makes the next reconcile.
//
// What the buildings ask. FreeholdBuildings (features/freeholds/net/freehold_buildings.h) shows an estate's well always, and its
// house, its storage chest and its bed once somebody owns it (where FreeholdLayout::house_stands lets a house stand), and asks
// `owned` for every estate in view on every tick, so `owned` answers from the cached owners and nothing else: it never reads the
// store and never loads the owners. F on a freehold's well comes here as `well_used`, F on its storage chest as `chest_used` and F
// on its bed as `bed_used` (docs/freeholds.md, "What stands").
//
// The purchase window (docs/freeholds.md, "The purchase window"). `well_used` opens it. The client draws it from a dialogue
// (FreeholdPurchaseDialogue, features/freeholds/data/freehold_purchase_dialogue.h), so the service asks `offer_refusal` -- rules a
// to f for whoever pressed F, at the middle of the estate's box as purchase(estate) judges them, with nothing written, priced or
// sent -- takes the dialogue's node for that refusal, and has the sink open the window on it
// (IFreeholdSink::open_purchase_dialogue). The window's "Yes!" comes back as `well_purchase`, which buys as purchase(estate) does
// (rules a to h, the store's transaction, the wallet, the owner map to every holder) and tells the outcome in a callout. Server
// choices, for no source says otherwise: any player may buy this way (`!freehold buy` stays a game master's), and a refusal the
// dialogue has no node for, a window that could not be opened and the outcome of the purchase are told in a line of text over the
// screen (IFreeholdSink::callout), because no wire is known for EFreeholdPurchaseErrorType.
//
// The storage chest (docs/freeholds.md, "The storage chest"). `chest_used` opens the warehouse window of the estate's OWNER, and of
// nobody else, and it is always the estate's window (area 2, INFERRED: no capture holds one; #216, "Retail split"): the
// shared items of the character -- its one item storage, the same at every Storage Clerk (#1638), the free chunks by the chunk definition of the
// node whose zone holds the middle of the estate's box (IFreeholdSink::node_at) -- beside a materials store of the estate's own. That
// node also judges the window's gates (level, citizenship, reputation). There is no setting for another window; the window opens through
// IFreeholdSink::open_storage. Who owns the estate is the cached owners' answer, checked against the rows before it refuses (`owns`, as
// an ownership refusal is). A refusal -- not the owner, the owners unreadable, no node under the estate, a window the sink could not open
// (among them a node that names no item chunks, which has no chest window) -- is a callout, like the well's.
//
// The bed (docs/freeholds.md, "The bed"). `bed_used` puts the rest effect on the estate's OWNER, and on nobody else: kBedRestEffect,
// "A Good Nights Sleep", +5% adventuring experience for an hour, through IFreeholdSink::put_effect. A second use leaves the one
// effect with a fresh hour (the record stacks by OverrideAlways), so every F counts and none adds up. The bed's own record
// (PlayerInteractionDef Furniture_Bed_Freehold) is for the owner alone on the client's side, and the probe of 2026-10-14 saw a client
// press F on it eight times after the estate was taken away: the owner check is this service's, the chest's (`owns`, checked against
// the rows before it refuses). Unlike the well's and the chest's F, the bed's has a reach, and the caller measures it: it hands in how
// far the presser stands from the bed and the reach F counts within (the tuning's plot reach, 0 when reach is not checked). A distance
// past the reach, a distance that is not known and a bed that is not open on the connection (-1) are refused, all of them only where
// the reach is checked. A refusal is a callout, like the chest's. Nothing is written, priced, opened or sent to the holders of the
// owner map.
//
// The plants (docs/freeholds.md, "Planting"). FreeholdPlanting (features/freeholds/net/freehold_planting.h) keeps the plants; this service
// answers it two things and gives a game master one verb. `owner_of` says who owns an estate, loading the owners where `owned` answers from the
// cache alone (the planting despawns the plants of an estate whose owner is not theirs, so a "nobody" that only means "nobody has asked the store
// yet" must never reach it); `owns` is public beside it. `!freehold grow <seconds>` makes every plant on the estate the game master owns that
// much older (IFreeholdSink::age_plants: the rows and the plants in memory), so that a client round can watch one grow. Nothing else of the
// plants is decided here.
//
// Threads: every call is made with the server's client_mu_ held -- the map from the world entry, the command from a typed
// line or from the console inbox's tick -- and the connections the sink hands out are only valid under it.
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_purchase_result.h"
#include "features/warehouse/wire/warehouse_rpc_codec.h"
#include "net/character/character_position.h"
#include "net/chat_commands.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_ref.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "storage/freehold_repository.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::freeholds {

/// A character the server is playing or can find by name, as the freehold rules read it.
struct FreeholdCharacter {
    std::string id;         // player.characters.id, which is also the FGuid's 32 hex digits for a character the lobby made
    std::string name;
    uint32_t level = 1;      // CharacterIdentity::level
    bool game_master = false;
    /// ClientState::position_current, centimetres; none until the client has reported one.
    std::optional<aoc::net::CharacterPosition> position;
    /// The copper it carries; none until its wallet was read this session (CharacterPersistence::wallet_restored): a price
    /// set against a purse that failed to load would be set against nothing.
    std::optional<int64_t> copper;
};

/// What a freehold costs, as the design data gives it, and what the wallet holds it in.
struct FreeholdPrice {
    uint64_t currency = 0;  // the CurrencyDef the wallet keeps its copper under (GameServer::copper_currency)
    double gold = 0;        // the price in gold, the number of the design data's equation as read: FreeholdService decides whether it is a price
};

class IFreeholdSink {
public:
    virtual ~IFreeholdSink() = default;

    /// design/freehold-estates.json's catalog, loaded on first use and kept for the process' life; empty without the file.
    virtual const FreeholdEstateCatalog& estates() = 0;
    /// Every connection, for a change to reach the ones that hold the map.
    virtual std::vector<aoc::net::ConnectionRef> connections() = 0;
    /// Reliable content blocks on the connection's GameState channel; false when a datagram could not be sent.
    virtual bool send_game_state_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                        const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// The character the connection plays, from its session (character_states_.snapshot); nullopt for a connection that
    /// plays none.
    virtual std::optional<FreeholdCharacter> character(const std::string& client_key) = 0;
    /// The online character called `name` -- the whole name, any case; nullopt when none is.
    virtual std::optional<FreeholdCharacter> online_character(const std::string& name) = 0;
    /// The level of the node whose zone holds the spot (x, y, z), in centimetres, as ENodeLevel (0 Wilderness to 6
    /// Metropolis). 0 where no node lies under the spot (no zone painted there, or a zone no node owns): that is the
    /// dialogue's Wilderness case, and rule e refuses it as it refuses any level below Village. nullopt when the spot has a
    /// node and its level is NOT KNOWN because the sink has not loaded the node levels (NodeLevelService::levels_loaded):
    /// the service then refuses with a reason of its own, never as "below Village" on a guess. The service asks it for rule
    /// e and decides nothing else from it.
    virtual std::optional<uint8_t> node_level_at(double x, double y, double z) = 0;
    /// The price of an estate in gold, the number the design data's equation gives and nothing made of it, or nullopt when the
    /// design data gives none (the equation is not there, or is no plain number): a purchase is then refused, never priced at a
    /// default. Every one of the 244 records carries PurchaseCosts of CostMultiplier 1 in the Gold currency
    /// (CurrencyDef 6064628901272551424, 0x5429e3da9aeb0000; design/reward-tables.json:15609), whose value is the EvalFormula
    /// of record 6064632774510903311, `Freehold_PurchaseCost`: the equation "100" (design/stat-formulas.json:4228-4231 names
    /// equation 0x5429e76069f50010, design/stat-equations.json:936-938). The sink reads it by name --
    /// StatDesignData::equation_named("Freehold_PurchaseCost"), then literal_bound (stats/stat_design_data.h) -- and hands it
    /// on. The service is the one place that decides what can be a price and turns gold into copper the way WarehouseService
    /// prices a tab: WarehouseCatalog::kCopperPerGold = 10000 (WarehouseService::on_purchase, features/warehouse/net/warehouse_service.cpp), so
    /// 100 gold is 1 000 000 copper.
    virtual std::optional<FreeholdPrice> purchase_price() = 0;
    /// A purchase committed: the character's wallet takes `balance` copper as the store left it (CharacterPersistence::
    /// apply_adjusted) and the client is told (replicate_wallet).
    virtual void adopt_balance(const std::string& client_key, uint64_t currency, int64_t balance) = 0;
    /// A purchase failed, or the store said the purse could not pay although memory thought it could: the wallet in memory
    /// may disagree with the database, so read it again (GameServer::reread_purse).
    virtual void reread_wallet(const std::string& client_key) = 0;
    /// The z a standing player's position has over the server's ground at (x, y), in centimetres: the ground the server's heights
    /// file gives there plus the middle of a capsule over it (TerrainHeights::kCapsuleMiddleAboveGroundCm, world/terrain_heights.h;
    /// a character's z is the middle of its capsule). It is the z `here` and `buy` judge an estate's box at once a character has
    /// landed, not the z `tp` puts it at (kLandingClearanceCm higher); a rock or structure the heights file does not know would
    /// hold it higher. nullopt when the server has no ground for the spot (off the landscape, or no heights file). `tp` asks it
    /// where the game master will stand, to put it over that spot and to say whether the estate's box holds it; the service knows
    /// no terrain.
    virtual std::optional<double> standing_z_at(double x, double y) = 0;
    /// Moves the character to (x, y, z) in centimetres through the GM teleport every `!tp` uses (GameServer::
    /// teleport_player): nullopt when taken up, otherwise why not.
    virtual std::optional<std::string> teleport(const std::string& client_key, double x, double y, double z) = 0;
    /// Opens the purchase window on `client_key`'s connection: the dialogue of FreeholdPurchaseDialogue, started at the node TOP
    /// choice `top_choice` leads to (FreeholdPurchaseDialogue::node_after), with the well `well_actor` as its speaker, `estate_name`
    /// in its title, closing past FreeholdPurchaseDialogue::kWellReachCm. False when no window was opened: the connection is gone,
    /// the dialogue data holds no such node, or the send failed. The service then tells the player in a callout.
    virtual bool open_purchase_dialogue(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& well_actor,
                                        int32_t top_choice, const std::string& estate_name) = 0;
    /// A line of text over the middle of the player's screen, the way a trade refusal is told (GameServer::send_trade_callout).
    /// False when the connection is gone or the line could not be sent.
    virtual bool callout(const std::string& client_key, const std::string& text) = 0;
    /// The record id of the node whose zone holds the spot (x, y, z), in centimetres -- the lookup `node_level_at` makes, the node
    /// itself instead of its level; 0 where no node lies under the spot (no zone painted there, a zone no node owns, or the zone
    /// maps not loaded). `chest_used` asks it for the middle of the estate's box.
    virtual uint64_t node_at(double x, double y, double z) = 0;
    /// Opens the warehouse window `id` for `client_key`'s connection, over the storage chest `chest_actor` (its actor, not its
    /// InteractableComponent), with the freehold chest's access config (WarehouseRpcCodec::kFreeholdChestAccess). `gate_node` is
    /// the node whose level, citizenship and reputation judge the window's gates; the window closes when the player has walked
    /// from the chest (settle_warehouse). False when no window was opened: the connection is gone, the warehouse service is not
    /// running, or it has no definition for `id`. The service then tells the player in a callout.
    virtual bool open_storage(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id, int64_t gate_node,
                              const aoc::protocol::emit::FIntrepidNetworkGUID& chest_actor) = 0;
    /// Puts the effect `effect_id` (a record of design/effect-records.json) on `client_key`'s character the way the engine puts its
    /// other self-effects on a caster by id (EffectEngine::put_on_caster): no ability, and the record's own duration. True when the
    /// effect stands on the character afterwards; false when the connection plays no character, the engine has no such record, or the
    /// effect did not stand. The service then tells the player in a callout.
    virtual bool put_effect(const std::string& client_key, uint64_t effect_id) = 0;
    /// A game master's `!freehold grow`: every plant standing on `estate` (a record id) is made `seconds` older -- the stored planted_at moves back
    /// in the rows (IFreeholdPlantRepository::age) and the plants the process holds move back by the same (FreeholdPlanting::age), so that the next
    /// tick shows the stage they have come to and a restart keeps it. Says how many plants were aged; nullopt when it was not done (the store failed,
    /// or no planting runs on this server), with the reason logged. The service has judged `seconds` (finite, above zero) and the estate (the
    /// caller's own) already.
    virtual std::optional<std::size_t> age_plants(int64_t estate, double seconds) = 0;
    /// Called whenever a freehold estate becomes claimed (`owned == true`) or unclaimed
    /// (`owned == false`) via purchase, GM grant, removal, or database reconcile.
    virtual void on_estate_ownership_changed(int64_t /*estate_id*/, bool /*owned*/) {}
    /// Handles `!freehold upkeep ...` when upkeep is configured; returns reply lines (empty when unavailable).
    virtual std::vector<std::string> upkeep_command(const aoc::net::ChatCommandInvocation& /*in*/) { return {}; }
};

class FreeholdService {
public:
    /// The level a character must have to buy: Freehold_Purchase_Dialog's choice 6064632757162999841.
    static constexpr uint32_t kMinimumLevel = 20;
    /// The lowest level the node whose zone holds the spot may have: Village, ENodeLevel 3
    /// (client type layout), choice 6064632757157756958.
    static constexpr uint8_t kMinimumNodeLevel = 3;
    /// How far over the spot where a character would stand on the ground `!freehold tp` puts it, in centimetres. Every other
    /// command that moves a player puts it over a known point and lets the client fall onto what is there, because the heights
    /// file knows no rock or structure and a player put into geometry cannot fall out of it (docs/moving-a-player.md, "Talking the
    /// client through it": the release lets the player land on whatever is under it). 150 cm is what `!tp <archetype>` and
    /// `!rares tp` leave (kTeleportBesideUpCm, a local of GameServer::gm_commands in game_server_console.inl) and what the
    /// elevator teleports leave (aoc::world::ActionTeleport::kArrivalAboveCm, world/action_teleports.h). None of them is shared,
    /// so the value is named here.
    static constexpr double kLandingClearanceCm = 150.0;
    /// The effect F on a freehold's bed puts on its owner: Furniture_Bed_Rest_XP_Bonus, "A Good Nights Sleep" -- a Buff of 3600 s whose
    /// one stat mod, Furniture_Bed_XP_Bonus, is +0.05 AdventuringXPAddMult (design/effect-records.json:18708-18722, the magnitude at
    /// :103506-103511). The bed's ActionResponse applies it to the player (ActionResponse.json:849085-849087 and :849180-849184 of the
    /// game archive's design data, which is not in the repo; the effect's own record Effect.json:304676-304694).
    static constexpr uint64_t kBedRestEffect = 0x5429e78fda090000ULL;

    /// Both outlive the service; neither is copied.
    FreeholdService(aoc::storage::IFreeholdRepository& store, IFreeholdSink& sink) : store_(store), sink_(sink) {}

    /// The owner map, for a connection whose GameState channel has just opened: every estate of the catalog in ReplicationID
    /// order, its owner or the zero FGuid, in one reliable bunch. The connection's key is what it now holds -- or zero, keeping
    /// it out of every change, when the send failed or when the store could not answer and the map went out with nobody
    /// owning anything: a map without the stored owners is no base to build a change on.
    void send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// `client_key`'s character buys the estate `estate` (a record id), by the rules above. The node of rule e is asked about
    /// the middle of the estate's box.
    FreeholdPurchase purchase(const std::string& client_key, int64_t estate);

    /// The character buys the estate whose box holds the spot it stands on. Unavailable, with a reason of its own, when its
    /// position is not known, no box holds it, or several do (the caller asks the player to name one). The node of rule e is
    /// asked about the spot the character stands on.
    FreeholdPurchase purchase_at(const std::string& client_key);

    /// What stands between `client_key`'s character and the estate `estate` (a record id) before gold is asked for: rules a to f,
    /// judged at the middle of the estate's box exactly as purchase(client_key, estate) judges them, or nullopt when none refuses.
    /// The purchase window's offer is made on that. Nothing is written, sent or priced and no wallet is asked (rules g and h are the
    /// payment's), but the owners are read as a purchase reads them -- loaded on first use, and read again before an ownership
    /// refusal stands (`reconcile`, which tells the holders of the map what differs) -- so a refusal here is the one the purchase
    /// would make. The reasons it gives are those of rules a to f alone.
    std::optional<FreeholdPurchase> offer_refusal(const std::string& client_key, int64_t estate);

    /// A game master's gift: `estate` becomes `target`'s, for nothing. Refused as a purchase is by rules a to d (so an owned
    /// estate stays owned and a character and an account keep their one); it skips e, f and g and may name an estate with no
    /// box.
    FreeholdPurchase grant(int64_t estate, const FreeholdCharacter& target);

    /// A game master's removal: the estate's owner is deleted, nothing is given back, and every holder of the map is told
    /// the estate has the zero FGuid. A store call that throws is followed by a reconcile: the owner gone from the rows is
    /// a Removed whichever way the call ended, the owner still there a StoreFailed, and rows that cannot be read either an
    /// OutcomeUnknown.
    FreeholdRemoval remove(int64_t estate);

    /// Updates the in-memory owner cache, broadcasts the zero FGuid to every holder, and fires ownership-change callbacks
    /// after `estate` was evicted externally (for example by FreeholdUpkeep).
    void evicted(int64_t estate);

    /// Whether anyone owns `estate` (a record id) in the owners as this process holds them: the copy `send_table` loaded, which
    /// is also what every holder of the map was last told, and nothing else. It never reads the store, never loads the owners
    /// and never reconciles them, so FreeholdBuildings can ask it for every estate in view on every tick. False until the owners
    /// are loaded (a world entry's `send_table`, or the first purchase, gift or `!freehold list | here | mine`; a removal does not
    /// load them) and for as long as the store cannot answer: the map a connection is sent before that shows nobody owning
    /// anything too. After that it follows the cache: a purchase, a gift, a removal and a reconcile change it in the same call
    /// that tells the holders.
    bool owned(int64_t estate) const;

    /// Loads owners from the store if not yet loaded and returns the set of all currently
    /// owned estate IDs, or nullopt if the store is unavailable.
    std::optional<std::set<int64_t>> owned_estate_ids();

    /// The character id that owns `estate` (a record id): the empty string when nobody does, nullopt when the owners cannot be read (the reason is
    /// logged). Unlike `owned` this LOADS the owners -- read from the store on first use, and again when the copy is behind (`loaded`) -- because
    /// its asker acts on a "nobody": FreeholdPlanting despawns the plants of an estate whose owner is not theirs (IFreeholdPlantingSink::
    /// estate_owner), and an owner reported missing only because nobody had asked the store yet would cost the owner their plants. A "nobody" the
    /// cached owners give stands only if the rows, read now, say it too (`reconcile`, as `owns` does for a refusal): an owner that arrived behind
    /// this process (another process sold or gave the estate) must not have its plants taken down.
    std::optional<std::string> owner_of(int64_t estate);

    /// Whether the character `who` owns `estate`: the cached owners' answer, and a "no" is only given if the rows, read again, say it too
    /// (`reconcile`) -- an owner that arrived behind this process (another process sold or gave the estate) must not be turned
    /// away from its own chest or bed. nullopt when the owners cannot be read, with the reason logged: neither a yes nor a no.
    std::optional<bool> owns(const FreeholdCharacter& who, const FreeholdEstate& estate);

    /// F was pressed on the well of `estate` (a record id): the pawn's 78 that FreeholdBuildings::well_named resolved to it, with
    /// the well's actor GUID. Opens the purchase window: `offer_refusal`, the dialogue's node for that refusal
    /// (FreeholdPurchaseDialogue::top_choice_for) and IFreeholdSink::open_purchase_dialogue. A refusal the dialogue has no node
    /// for, and a window the sink could not open, are told in a callout instead (a server choice: no wire is known for
    /// EFreeholdPurchaseErrorType). No reach check here (a server choice, docs/freeholds.md, "What stands"): F on a well is taken
    /// from where the player stands, and the window closes once the player is past FreeholdPurchaseDialogue::kWellReachCm. Any
    /// player may open it; there is no game master gate on this path.
    void well_used(const std::string& client_key, int64_t estate, const aoc::protocol::emit::FIntrepidNetworkGUID& well_actor);

    /// F was pressed on the storage chest of `estate` (a record id): the pawn's 78 that FreeholdBuildings::furniture_named resolved to
    /// it, with the chest's actor GUID. Opens the warehouse window of the estate's owner -- and only its owner's: the node's, or the
    /// estate's own, by the mode the service was built with (see "The storage chest" above). The node is the one whose zone holds the
    /// middle of the estate's box (IFreeholdSink::node_at), as the purchase's rule e judges it. A character that does not own the
    /// estate, owners that cannot be read, a spot in no node, and a window the sink could not open are told in a callout and open
    /// nothing. No reach check here (a server choice, as the well's): the window closes once the player is past the reach of the chest
    /// (settle_warehouse). Nothing is written, priced or sent to the holders of the owner map.
    void chest_used(const std::string& client_key, int64_t estate, const aoc::protocol::emit::FIntrepidNetworkGUID& chest_actor);

    /// F was pressed on the bed of `estate` (a record id): the pawn's 78 that FreeholdBuildings::furniture_named resolved to it.
    /// Puts kBedRestEffect on the presser (IFreeholdSink::put_effect) -- and only the estate's owner: the cached owners' answer,
    /// checked against the rows before a "no" stands (`owns`), as the chest's. `distance_cm` is how far the presser stands from the
    /// bed as the caller measured it (GameServer::object_distance to the bed's place: across the ground, and the height past 4 m);
    /// nullopt when the player's place is not known, -1 for a bed that is not open on this connection. `reach_cm` is the farthest F
    /// counts from (the tuning's plot reach), 0 when reach is not checked. Where it is checked, a distance past it, one that is not
    /// known and -1 are refused; where it is not, the distance is not looked at. A character that does not own the estate, an estate
    /// the catalog lacks, owners that cannot be read, a bed out of reach and an effect the sink could not put on are told in a
    /// callout and put nothing on. Nothing is written, priced, opened or sent to the holders of the owner map.
    void bed_used(const std::string& client_key, int64_t estate, std::optional<double> distance_cm, double reach_cm);

    /// The window's "Yes!" (the ActionResponse FreeholdPurchaseDialogue::kPurchaseResponse) for the well of `estate`: the
    /// purchase purchase(client_key, estate) makes, then a callout of the outcome -- "<estate> is yours", or the refusal's
    /// reply_text. Estate 0 (the window's speaker is no freehold's well) is only logged. Any player: no game master gate.
    void well_purchase(const std::string& client_key, int64_t estate);

    /// `!freehold list [text] | here | mine | buy [estate] | grant <player> <estate> | remove <estate> | tp <estate> | grow <seconds>`
    /// (docs/chat-commands.md): one reply per line. `grant`, `remove`, `tp` and `grow` are for game masters and refused for anyone
    /// else here; the others answer whoever invokes them, so who may type `!freehold` at all is the caller's rule. `list`
    /// shows at most fifteen estates, the limit `!gatherable list` has. A name is read as `!goto` reads one (world/
    /// name_match.h): the estate's name in any case with underscores as spaces, or a fragment only one estate's name holds.
    /// `grow` makes every plant on the estate the caller OWNS that many seconds older (IFreeholdSink::age_plants; docs/freeholds.md,
    /// "Planting", Decision 9), so that a client round can watch one grow: a number above zero, and a caller that owns no estate is told so.
    void command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in);

    /// One update's field record as one GameState content block: the field's index and the GameState's bound
    /// (EstateOwnerCodec::kFieldIndex, ::kFieldMax) under a single header, the way NodeLevelService::field_block does it
    /// (protocol/emit/actor_content_block.h). `delta` is EstateOwnerCodec::delta's.
    static aoc::protocol::emit::BunchWriter field_block(const aoc::protocol::emit::BunchWriter& delta);

private:
    using Owners = std::map<int64_t, aoc::storage::FreeholdOwnership>;

    /// The owners as this process holds them: loaded from the store on first use and kept from then on, reconciled (see
    /// `reconcile`) on the first use after the copy was marked behind (`owners_behind_`). Null while the store cannot answer,
    /// with its error in `why`. A failure is never kept: the next call asks the store again.
    Owners* loaded(std::string& why);

    /// Reads the rows again and makes them the cache. Every estate of the catalog whose owner differs from the copy it
    /// replaces is sent to the holders of the map as one change (send_to_holders: the same item and key handling a purchase
    /// or a removal uses); an estate outside the catalog is replaced without a send, no client ever heard of it. A copy that
    /// was never loaded has told nobody anything, so nothing is sent for it. False, with the store's error in `why`, when the
    /// rows cannot be read: the copy and what the holders were told are then left as they were.
    bool reconcile(std::string& why);

    /// A write to the store threw -- possibly after its commit landed. Reconciles, and answers who owns `estate` now: the
    /// character's id, the empty string for nobody, or nullopt when the rows cannot be read either (the copy is then marked
    /// behind, so the next use tries again).
    std::optional<std::string> owner_after_failed_write(int64_t estate);

    /// How `purchase` and `offer_refusal` both begin: the character `client_key` plays and the estate `estate_id` names, with rule a
    /// judged -- a connection that plays a character, an estate the catalog holds, and one painted somewhere (it has a box).
    /// nullopt, with `buyer` and `estate` set, when they stand; otherwise the refusal, and the two are left as they were.
    std::optional<FreeholdPurchase> buyer_and_estate(const std::string& client_key, int64_t estate_id, FreeholdCharacter& buyer,
                                                     const FreeholdEstate*& estate);

    /// A purchase after the sink's facts are in hand: rules b to h. `at` is the spot rule e asks the node about.
    FreeholdPurchase buy(const std::string& client_key, const FreeholdCharacter& buyer, const FreeholdEstate& estate,
                         const std::array<double, 3>& at);

    /// Rules b to f for `buyer` and `estate`, `at` being the spot rule e asks the node about: the owners loaded (a store that
    /// cannot answer is a refusal of its own), the ownership rules, the node's level and the character's level. nullopt when
    /// the payment may be asked (rule g). `account` is what ownership_refusal leaves for the owner the write adds. `buy` and
    /// `offer_refusal` both end here, so the offer and the purchase cannot disagree.
    std::optional<FreeholdPurchase> standing_refusal(const FreeholdCharacter& buyer, const FreeholdEstate& estate,
                                                     const std::array<double, 3>& at, std::string& account);

    /// Rules b, c and d for `who` and `estate`: the refusal, or nullopt when the store may be asked. A refusal the cached
    /// owners make (b, c, d's character half and d's account half) is only made if the rows, read again, make it too
    /// (`reconcile`); a read that fails is a refusal of its own. Rule d's account half reads the character's account from
    /// the store and leaves it in `account`, which the owner the write adds is cached with. A store that cannot answer, or
    /// a character it does not hold, is a refusal of its own. Needs `loaded` to have succeeded.
    std::optional<FreeholdPurchase> ownership_refusal(const FreeholdEstate& estate, const FreeholdCharacter& who,
                                                      std::string& account);

    /// Rules b, c and d against the cached owners as they stand, without reading them again.
    std::optional<FreeholdPurchase> ownership_check(const FreeholdEstate& estate, const FreeholdCharacter& who,
                                                    std::string& account);

    /// The store has made `estate` `who`'s: the cache takes it and the holders of the map are sent the change.
    void now_owned(const FreeholdEstate& estate, const FreeholdCharacter& who, const std::string& account);

    /// Every connection that holds the map is sent `estate` with `owner_character` as its owner (empty: the zero FGuid),
    /// one item, the key one on against the one it holds. The owner is given, not read from the cache: `reconcile` sends
    /// the rows' owner while the cache still holds the old one. A send that fails zeroes that connection's key.
    void send_to_holders(const FreeholdEstate& estate, const std::string& owner_character);

    /// The estate `text` names, or null with `refusal` the reply that says why not (no match, or a fragment several estates
    /// hold, with the names to choose from).
    const FreeholdEstate* find_estate(const std::string& text, std::string& refusal);

    /// The estate's name for a reply; "estate <id>" for one the catalog does not hold, empty for id 0.
    std::string label_of(int64_t estate);

    /// The reply for an outcome, with the estate's name in front when it is known.
    std::string reply_text(const FreeholdPurchase& outcome);

    /// "yours", "owned", "free", or "free, no box": how `viewer` (a character id) sees the estate.
    static const char* state_of(const Owners& owners, const FreeholdEstate& estate, const std::string& viewer);

    /// The estate `character` (a character id) owns among `owners`: its record id, or nullopt when it owns none. A character owns
    /// one (node.freehold_owners' unique owner_character), so there is at most one; were there two in a copy, the first of the map
    /// (the lowest record id) is the answer, so that `!freehold mine` and `!freehold grow` name the same estate.
    static std::optional<int64_t> estate_owned_by(const Owners& owners, const std::string& character);

    void list_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in);
    void here_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in);
    void mine_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in);
    void buy_command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in);
    void grant_command(const aoc::net::ChatCommandInvocation& in);
    void remove_command(const aoc::net::ChatCommandInvocation& in);
    void tp_command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in);
    void grow_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in);
    void upkeep_command(const aoc::net::ChatCommandInvocation& in);

    aoc::storage::IFreeholdRepository& store_;
    IFreeholdSink& sink_;
    /// estate record id -> its owner, for every owned estate, once loaded. PER PROCESS: a second process serving the same
    /// world keeps its own copy and does not hear of this one's writes. What keeps them honest is the database: node.
    /// freehold_owners' primary key (an estate has one owner), its unique owner_character (a character owns one) and its
    /// partial unique owner_account (an account owns one, bar the shared development account), and the store's transaction,
    /// which classifies a conflict from the rows and not from this copy. So a stale copy never lets a purchase through
    /// twice. It CAN be wrong the other way: it can hold an owner whose row is gone (another process removed it, or the
    /// lobby deleted the character and `on delete cascade` took the row), and then it would refuse a purchase for an owner
    /// that no longer exists and keep sending that owner to new world entries -- which is why a refusal it would make is
    /// checked against the rows first (`reconcile`) and why it is never dropped: it is what the holders were told, and the
    /// baseline `reconcile` compares the rows with.
    std::optional<Owners> owners_;
    /// The store reported a conflict the copy did not know of, so the copy is behind the rows: the next `loaded` reconciles.
    /// Also set when the reconcile after a failed write could not read the rows (the commit may have landed).
    bool owners_behind_ = false;
};

}  // namespace aoc::freeholds
