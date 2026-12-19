#pragma once
// The player trade between two players (docs/player-trade.md section 14, "This server", :2501-3671). Not the commodity trade of the nodes (docs/trading.md).
// The wire is features/player_trade/wire/trade_rpc_codec.h, the checks and the swap that end a trade are features/player_trade/net/trade_settlement.h, and the
// numbers are features/player_trade/data/trade_rules.h. The doc labels every rule captured, derived or choice; the comments here carry its line numbers.
//
// The flow: a request (812) names the player asked and is either refused with a 211 or told to the target as a 251 with the target's flag (:2587-2656). The
// target answers (813): ACCEPT opens the trade with a 126 to each player, every other value goes back to the requester as a 211, and an answer that does not
// come in 65 s is a 211 TIMEOUT (:2658-2676, :3701-3709). In the open trade (:2700-2916) each side offers (1010, shown to both players as a 313 once the offer holds),
// locks (1011, told as a 178), may unlock (296) and confirms (FINALIZE, told as a 294). When both have confirmed the swap is settled and the completion goes
// out in two phases, P1 at once and P2 from the tick (:2926-3125). A trade that ends before the swap ends in a 139 FAILURE (:3435-3482).
//
// The checks of a request and of an answer (decided 2026-10-24): the 812 is refused with a 211 naming the guid it carried -- in this order, PLAYER_NOT_FOUND, BUSY (a
// request or a trade of either player, or either in combat), REJECT_CORRUPTED (either Corrupted), REJECT_DISTANCE (either dead or without a position, or the two more
// than 10 m apart: trade_rules.h kRequestMostSquaredDistance) -- and every 813 that matches a request is checked again, whatever its value, when it is taken:
// REJECT_CORRUPTED when either is Corrupted, else REJECT_DISTANCE when either is in combat or dead, without a position or too far; and then the request ends as a
// DECLINE ends it, a 211 to each player and no 126 (docs/player-trade.md:2587-2656, :2677-2698). After the answer there is no check of distance or combat again:
// leaving the partner behind ends a trade, the distance does not (:3482-3491).
//
// What it keeps: the pending requests and the open trades, by the connection each player is on. A player is in one request or one trade at most
// (:2614-2615), and a trade does not outlive either connection (`forget`, below). Each side of a trade is OPENED, LOCKED or TRADE_CONFIRMED, the client's
// ETradeState (client type layout), with the last valid offer it made and when the server handled it.
//
// What it never touches: a socket, the database, an inventory, GameServer. The world and the connections go through ITradeSink, which GameServer implements
// with a private relay, the way PartyService reaches IPartySink (party_service.h:38-67; docs/player-trade.md:2533-2549). The checks of an offer and the swap
// are the sink's `check_offer`, `check_lock`, `check_finalize` and `settle`: the service decides when they run and what to send after them, never how. Every call
// into the service is made with the server's client_mu_ held.
#include "features/player_trade/data/trade_enums.h"
#include "features/player_trade/net/trade_settlement.h"
#include "features/player_trade/wire/trade_rpc_codec.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::player_trade {

class ITradeSink {
public:
    /// A seated player on a connection. Unlike the party's, a bot is one (docs/player-trade.md:2538-2540): a test bot can be a side of a trade.
    struct Player {
        std::string key;            ///< The connection.
        std::string character_id;
        std::string name;
        std::string class_name;     ///< The class the character's stored inventory is opened with (Side::class_name).
        Guid guid{};                ///< CharacterGuidCodec::parse(character_id): the guid the wire names the player by. Never the zero guid; a character whose id
                                    ///< is not an FGuid is no Player here (player_by_key answers nullopt).
        std::string account_id;     ///< Optional account id for Corrupted-drop return-block checks.
    };

    virtual ~ITradeSink() = default;

    // ---- Lookups ----

    /// The player seated on a connection; nullopt for an unknown key or a connection with no character.
    virtual std::optional<Player> player_by_key(const std::string& client_key) = 0;
    /// The seated player whose CharacterGuidCodec::parse(character id) is `guid`, of every seated connection and the bot too (docs/player-trade.md:2589-2600);
    /// nullopt when none matches, and then the relay logs the guid with the guids of everyone connected (:2596-2600; section 13 says why it may not match).
    virtual std::optional<Player> player_by_guid(const Guid& guid) = 0;
    /// Whether the player on that connection is Corrupted (PvpTier::Corrupted, features/pvp/net/pvp_flags.h:35; docs/player-trade.md:2605-2607).
    virtual bool corrupted(const std::string& client_key) = 0;
    /// What the checks of a request and of an answer read of one player besides Corrupted (docs/player-trade.md:2616-2656, :2677-2698): where the player stands, and
    /// whether it is in combat or dead.
    struct Standing {
        /// The position the server holds for the player, x y z in cm; nullopt when it holds none, and then no distance can be measured and the player is refused as
        /// a player too far is (a choice, :2635-2636).
        std::optional<std::array<double, 3>> position;
        /// The server's own state, `world::Character::in_combat()`: the client never sees a character in combat, for the server writes `bInCombat` as 0 (:2630-2634).
        bool in_combat = false;
        /// `world::Character::dead()`.
        bool dead = false;
    };
    /// The standing of the player on that connection now; the connection is a seated player's (player_by_key found it). Read only.
    virtual Standing standing(const std::string& client_key) = 0;
    /// Whether the account behind that connection is on probation (features/accounts/data/probation_rules.h, docs/accounts.md "Probation"): the text the player is told
    /// when it may not trade, nothing when it may. A new account, one linked to a ban and one whose check is still pending may not (fail closed). Not part of the
    /// retail protocol: the request and the answer are refused last, with REJECT (5) and a callout. The default is a sink with no accounts: everybody may.
    virtual std::optional<std::string> probation(const std::string& client_key) { (void)client_key; return std::nullopt; }

    // ---- Sends. Best effort: nothing says whether they arrived, and a send to a bot is dropped at the socket (docs/player-trade.md:3182-3184). ----

    /// An S>C RPC on the player controller (a field of TradeRpcCodec::kClient*).
    virtual void send_controller_rpc(const std::string& client_key, uint32_t field, const BunchWriter& parameters) = 0;
    /// Sets bTradeInProgress of the player on that connection (docs/player-trade.md:3186-3207): its own flag, sent to that player, and its partner flag, sent to
    /// every open view of that player -- never to the player, never to a bot. One call is one moment of the table of section 10 (:1082-1089).
    virtual void set_trade_flag(const std::string& client_key, bool on) = 0;
    /// The callout of a refused LOCK or FINALIZE, to that player only, now: a callout-queue add with this text (type 1, chat category 2, node level 0; captured,
    /// docs/player-trade.md:774-775), removed 3033 ms later, through the state of the gathering callout (:2836-2849). The texts are the four of trade_rules.h:
    /// the cooldown's, the cap's, and the two room texts, a LOCK's and a FINALIZE's.
    virtual void send_callout(const std::string& client_key, const std::string& text) = 0;
    /// The player's wallet block as the wallet stands now (OwnerInfo field 27 Currencies; docs/player-trade.md:904-912). The service calls it only for a net
    /// debit in P1 and a net credit in P2 (:3067-3077).
    virtual void send_wallet(const std::string& client_key) = 0;
    /// P1 of the completion for one player (docs/player-trade.md:2994-3004): the 266 with minus `done.copper_given` (0 when none), then the 236 Removes of the
    /// items it gave (the giver as instigator, toast type 16). Not the wallet. After it the relay runs the equipment sync of `done.after`, the inventory the swap
    /// stored, and only here (:3081-3089); the sync sends nothing, a trade moves no equipped item. P1 has no story check: recount_story_items is called once a
    /// player, in P2.
    virtual void send_given(const std::string& client_key, const SideDone& done) = 0;
    /// P2 of the completion for one player (docs/player-trade.md:3005-3017): the 266 with plus `done.copper_got` (0 when none), then the 236 Adds of the stacks the
    /// trade grew (a zero instigator, toast type 6), made from the bags as they are at P2 and not from `done.before` and `done.after`, which are the commit's (a
    /// choice, 2026-10-20; :3018-3055). Not the 139, the flags or the wallet: the service sends those after it, in that order. The relay runs no equipment sync
    /// here (P1 ran it) and no story check, which is recount_story_items's.
    virtual void send_received(const std::string& client_key, const SideDone& done) = 0;
    /// The story quests' check of one player's items after the trade (the relay runs story_items_changed), with `done.acquired` as the items it acquired: what it
    /// received counts for a quest's MaterialItemAcquisition as a bought or looted item does. The service calls it once a player who is still connected, in P2, after
    /// that player's 139 SUCCESS and after every flag and every wallet block of the trade has gone out, so that no quest update falls between a 236 and a 139 (a
    /// choice: no capture has a quest-counted item). Never in P1. Only the service knows when the last 139 has gone out.
    virtual void recount_story_items(const std::string& client_key, const SideDone& done) = 0;

    // ---- The swap ----

    /// The checks of settle() for one side, made against the character now, nothing changed or stored (TradeSettlement::check_offer; docs/player-trade.md:2716-2725):
    /// the reason of the first check that fails, or nothing when the offer holds. Does not throw.
    virtual std::optional<Reason> check_offer(const Side& side) = 0;
    /// The checks of a LOCK of `own` whose partner offers `partner`, made against the characters now, nothing changed or stored (TradeSettlement::check_lock;
    /// docs/player-trade.md:1520-1544, :2789-2803): the reason of the first check that fails, in retail's order -- the offer of `own` is not valid now, the purse
    /// would end past the cap (Reason::WalletCap), the room for what `own` would receive is lacking (Reason::NoRoom) -- or nothing when the LOCK may go on. Does not throw.
    virtual std::optional<Reason> check_lock(const Side& own, const Side& partner) = 0;
    /// The checks of a FINALIZE of `own` whose partner offers `partner` (TradeSettlement::check_finalize; docs/player-trade.md:1547-1569, :2869-2896): check_lock's
    /// without the cap, which a FINALIZE does not look at again. Does not throw.
    virtual std::optional<Reason> check_finalize(const Side& own, const Side& partner) = 0;
    /// The swap of `a` and `b`, the requester and the target (TradeSettlement::settle over the server's store). Does not throw. After NotStored the relay sends
    /// both players' inventories and wallets again before it returns (trade_settlement.h:183-184; docs/player-trade.md:3139-3141, :3150-3152): the service
    /// only ends the trade.
    virtual Outcome settle(const Side& a, const Side& b) = 0;

    // ---- The world ----

    /// A random guid of version-4 shape, never the zero guid (docs/player-trade.md:2664-2666; section 6). The trade's own.
    virtual Guid new_guid() = 0;
    virtual std::chrono::steady_clock::time_point now() = 0;
};

class TradeService {
public:
    using Clock = std::chrono::steady_clock;

    /// `backpack_capacity` is the size of a character's backpack, which a stored inventory is opened with (Side::backpack_capacity), as
    /// DeconstructionService takes it.
    TradeService(ITradeSink& sink, uint32_t backpack_capacity) : sink_(sink), backpack_capacity_(backpack_capacity) {}

    /// A trade RPC the client sent (TradeRpcCodec::handles: 812, 813, 1010, 1011). `end` is the end of the block in bits, `pos` where its parameters start. A
    /// block that does not decode is dropped and logged and changes nothing (docs/player-trade.md:2559-2560).
    void on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);

    // The four things a player can ask for, decoded. on_rpc calls them, and so does the dev command that acts as the bot (docs/player-trade.md:3519-3524), which
    // has no wire to read.

    /// 812: the player asked is `target` (docs/player-trade.md:2587-2656). Refused, in this order, as not found, busy (a request or a trade of either, or either in
    /// combat), Corrupted (either) or too far (either dead or without a position, or more than 10 m apart); the rest is the checks of the comment at the top.
    void request(const std::string& client_key, const Guid& target);
    /// 813: the answer to the request of `requester` (docs/player-trade.md:2658-2698). Checked again once it matches the pending request, whatever its value: a
    /// failure is a 211 to each player and the end of the request, and no 126.
    void answer(const std::string& client_key, const Guid& requester, TradeRequestResponse response);
    /// 1010: the sender's offer in the trade `trade` (docs/player-trade.md:2710-2781). Dropped from a side that is LOCKED or CONFIRMED, with a log line (:2726-2736),
    /// and, with a Suspect line, when its Version is not above the last accepted one of its side (:2737-2747); an accepted one reopens a partner that is LOCKED (:2757-2770).
    void offer(const std::string& client_key, const Guid& trade, const TradeItems& items);
    /// 1011: a step of the trade `trade` with the player `partner` (docs/player-trade.md:2782-2916). A CANCEL_TRADE ends the trade for both players, a 139 FAILURE to each
    /// (:2897-2907), and it may name the zero guid as the partner, as a stock client's X does (:2908-2916).
    void transaction(const std::string& client_key, const Guid& partner, const Guid& trade, TradeTransactionRequest step);

    /// Requests past kRequestTimeout are answered with a TIMEOUT, and the P2 that is due is sent. Once per server pass.
    void tick(Clock::time_point now);

    /// A connection going away: called BEFORE its character is unseated (GameServer::forget_connection_locked), so the sink still finds the player. Ends the
    /// request or the trade it is in; the other player is sent a FAILURE (docs/player-trade.md:3448-3449, :3458-3459). Drops the death `died` remembers for it.
    void forget(const std::string& client_key);
    /// The player died (settle_player_death under state->dead): ends its request or trade; both players are sent a FAILURE (docs/player-trade.md:3449-3450,
    /// :3459-3461). Once a death: settle_player_death asks on every keepalive while the player lies dead, so `died_at` (Character::died_at, the time of the death)
    /// tells one death from the next ask, as the wear of a death is settled once (src/net/durability_service.cpp:226-227). The service acts on a death the first
    /// time it is told; a repeat of it does nothing: no RPC, no flag, no log line. A request or an answer is refused while either player is dead (docs/player-trade.md:2616-2656,
    /// :2677-2698), so no request and no trade is opened under a death; a later death, which has another time, ends what the player is in then. A trade whose
    /// swap is stored and waits for P2 is not ended by a death (`leave`); the death is logged once.
    void died(const std::string& client_key, Clock::time_point died_at);
    /// The player was teleported (EmberspringService::teleport_player): ends what the player is in as `died` does (docs/player-trade.md:3449-3450, :3461-3468),
    /// for each teleport: a teleport is an event the service is told of once, not a state it is asked about on every pass.
    void teleported(const std::string& client_key);

    /// The client's ETradeState: OPENED 0, LOCKED 1, TRADE_CONFIRMED 2 (client type layout).
    enum class State : uint8_t { Opened, Locked, Confirmed };
    /// The SDK's name of a State (OPENED, LOCKED, TRADE_CONFIRMED), as the service's log lines write it; the dev command's lines (player_trade_command.h) use it too.
    static const char* state_name(State state);

    /// What the service holds about one connection's request or trade, read back the way the party frame reads PartyService::view_of. The dev command
    /// (features/player_trade/dev/player_trade_command.h, docs/player-trade.md:3517-3599) acts with the guids this gives it and tells what the service did.
    struct View {
        /// Asking: this connection asked `other` and has no answer yet. Asked: `other` asked this connection. Trading: an open trade with `other`.
        enum class Kind : uint8_t { Asking, Asked, Trading };
        Kind kind = Kind::Trading;
        ITradeSink::Player self, other;
        // The rest is a trade's: Kind::Trading only.
        Guid trade{};
        State self_state = State::Opened, other_state = State::Opened;
        TradeItems self_offer, other_offer;   ///< The last valid offer of each side, the Version of its 1010 included.
        bool settled = false;                 ///< The swap is stored and P2 is still due: the trade takes no more 1010 or 1011 (`Trade::completing`).
    };
    /// The request or the trade `client_key` is in, as it stands now; nullopt when it is in none. A player is in one at most (docs/player-trade.md:2614-2615).
    std::optional<View> view_of(const std::string& client_key) const;

    /// Whether the trade flag (bTradeInProgress) of the player on that connection is set, which the rules on the flag ask (docs/player-trade.md:3236-3241; "The flags", :3186-3224).
    /// It is on for the target of a request from the 251 and for both players of a trade from the requester's 126, until the request or the trade ends; the player who asked
    /// has none while the request waits, and one whose connection went away after the swap was stored has none either, though its trade stands until P2. Read off the registry,
    /// which every path changes before it tells the sink, so it is the flag ITradeSink::set_trade_flag last gave that player and there is no second state to keep.
    bool trade_in_progress(const std::string& client_key) const;

    /// Whether the item instance `id` is in the last accepted offer of the player on that connection, in a trade that stands: the one question of the slot lock
    /// (docs/player-trade.md:3275-3294; retail locks the storage node of an item when an accepted 1010 adds it and unlocks it when an accepted 1010 drops it, :1828-1837),
    /// which the guards ask and refuse an offered item on (:3295-3315). It is read off the offer the service holds, so an invalid 1010 changes nothing and the lock stays, an
    /// accepted one replaces the offer and drops what it leaves out, and a trade that has ended is no longer in the registry (choice: whether retail clears the lock at a decline
    /// or any other ending is not in the sources, :3278-3294). A trade whose swap is stored stands until its P2, and its offer with it: what it offered is out of the bags by then.
    /// A pending request has no offer, and a side whose connection went away after the swap was stored (`gone`) offers nothing, as it has no flag (`trade_in_progress`).
    ///
    /// Two ids are the same item when CharacterGuidCodec::parse reads the same four words in both, so the case of a hex digit does not matter. An id that does not parse -- not
    /// 32 hex digits, or all zero -- is never offered, whatever the offer holds: GameServer::same_item_guid is not the model, for it answers true for an id of another length.
    bool offered(const std::string& client_key, std::string_view id) const;
    /// The same question for a caller that already holds the four words of an FGuid (the Guid of the wire, CharacterGuidCodec::parse's words), so that it need not format them
    /// to text to have them parsed again. The zero guid is never offered.
    bool offered(const std::string& client_key, const Guid& id) const;

private:
    using Player = ITradeSink::Player;

    /// How a player left: the sink's hooks (docs/player-trade.md:3458-3468).
    enum class Leaving : uint8_t { Disconnected, Died, Teleported };

    /// A request waiting for the target's answer.
    struct Request {
        Player requester, target;
        Clock::time_point expires{};
        bool has(const std::string& client_key) const { return requester.key == client_key || target.key == client_key; }
    };
    /// One side of a trade.
    struct Member {
        Player player;
        State state = State::Opened;
        TradeItems offer;                                   ///< The last valid offer, the Version of its 1010 included; the next 1010 needs a Version above it (:2737-2747).
        std::optional<Clock::time_point> offered_at;        ///< When the server last handled a valid 1010 of this side; the partner's LOCK cooldown reads it.
        std::optional<Clock::time_point> stamped_at;        ///< When the server last accepted a LOCK or a FINALIZE of this side: its stamp, which its own LOCK and FINALIZE
                                                            ///< cooldowns read (docs/player-trade.md:2811-2833). An UNLOCK neither restarts nor clears it.
        bool gone = false;                                  ///< Its connection went away after the swap was stored; P2 skips it.
    };
    /// An open trade: [0] is the requester and [1] the target.
    struct Trade {
        static constexpr size_t kNobody = 2;
        Guid guid{};
        std::array<Member, 2> members;
        bool completing = false;                            ///< The swap is stored and P2 is due at `pays_at`; the trade takes no more 1010 or 1011.
        Clock::time_point pays_at{};
        std::array<SideDone, 2> done;
        /// Which side `client_key` is: 0, 1 or kNobody.
        size_t index_of(const std::string& client_key) const {
            return members[0].player.key == client_key ? 0 : members[1].player.key == client_key ? 1 : kNobody;
        }
    };

    std::optional<Player> seated(const std::string& client_key, uint32_t field);
    bool busy(const std::string& client_key) const;
    /// The trade the RPC names, when `client_key` is a member of it with that guid and, for a 1011, names the partner (`partner` is not null; `transaction` passes
    /// null for a CANCEL_TRADE that names the zero guid, which ends the trade); otherwise a Suspect line says which and the answer is trades_.end()
    /// (docs/player-trade.md:2702-2709, :3495-3506).
    std::list<Trade>::iterator trade_named(const std::string& client_key, const Guid& trade, const Guid* partner, uint32_t field);
    /// What `player` puts in with `offer`, as the settlement takes it (trade_settlement.h:68-75).
    Side side_of(const Player& player, const TradeItems& offer) const;

    /// A 211 with `response`, naming `named`, to `requester`, and a log line that says why (`why`): the one value covers several conditions.
    void refuse(const Player& requester, const Guid& named, TradeRequestResponse response, const std::string& why);
    void open(const Request& accepted);
    void lock(Trade& trade, size_t mine);
    void unlock(Trade& trade, size_t mine);
    void finalize(std::list<Trade>::iterator found, size_t mine);
    /// Sends the unlocked side `index` back to OPENED and a 296 naming it to both players.
    void reopen(Trade& trade, size_t index);
    /// Both sides have confirmed: the swap is settled and P1 goes out, or the trade ends in a FAILURE.
    void complete(std::list<Trade>::iterator found);
    /// P2 for every side that is still connected, in three passes: the 266, the 236 and the 139 to each side; then the flags and the wallets, so no player is sent
    /// the other's partner flag before its own 139 (docs/player-trade.md:933-937, :3005-3009); and last the story check of each side (recount_story_items), so
    /// that no quest update falls into an order the captures show.
    void pay(const Trade& trade);
    /// Removes the trade, sends a 139 FAILURE to each side `tell` names, and then puts both flags back to 0 (every 139 before any flag, as in P2). The trade is gone
    /// from the registry before the sink is called.
    void end_trade(std::list<Trade>::iterator found, std::array<bool, 2> tell, const std::string& why);
    void leave(const std::string& client_key, Leaving how);
    void tell_both(const Trade& trade, uint32_t field, const BunchWriter& parameters);

    ITradeSink& sink_;
    uint32_t backpack_capacity_;
    std::list<Request> requests_;
    std::list<Trade> trades_;
    /// The death `died` last acted on, by connection (Character::died_at): the same death is not acted on twice. `forget` drops it with the connection.
    std::map<std::string, Clock::time_point> deaths_;
};

}  // namespace aoc::player_trade
