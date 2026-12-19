#pragma once
// The mayor's Commissions tab at runtime (docs/mayor-commissions.md): the panel's 804 (ServerRequestMayoralCommissionHand)
// is answered with a 228 built from the node's stored state, and the mayor's 750 (ServerPurchaseMayoralCommission)
// buys a commission from the hand for the node's treasury copper.
//
// A node's hand is drawn from the NCS commission ids its modifications give it (MayorCommissionCatalog::pool) the
// first time anyone asks and again once MayoralCommissionHandRefreshTimes (4 h) have passed -- a lazy check, made
// when the hand is read or bought from. A purchase debits the treasury the record's cost (the copper the Treasury
// tab shows), moves the record from the hand to an active slot with a fresh FGuid and an ExpirationTime on the
// GameClock, and sends nothing itself: retail's panel bundles an 804 and an 805 with every 750, and the 228 and 256
// answering those carry the result (docs/mayor-commissions.md "Flow"). An active commission expires into a cooling
// entry that ends after the cooldown (`tick`); one completed MayoralCompletionCount times retires into a cooling entry marked
// completed (`staged_completion`). Cost, expiration and cooldown are each record's own
// (MayorCommissionCatalog::terms(record)).
//
// Nothing here touches a socket, the database or a clock: all three go through IMayorCommissionSink, which
// GameServer implements with a private relay (docs/code-conventions.md). Threads: every call is made under the
// server's client_mu_, the same as NodeTaxes.
#include "features/commissions/data/mayor_commission_catalog.h"
#include "features/commissions/data/mayor_commission_state.h"
#include "features/commissions/data/mayor_node_reward_catalog.h"
#include "features/commissions/wire/mayor_commission_codec.h"
#include "net/connection/client_state.h"
#include "util/random_hex.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::net {

class IMayorCommissionSink {
public:
    virtual ~IMayorCommissionSink() = default;

    /// Every stored node (MayorCommissionStore::load_all). Throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::NodeMayorCommissions> load_all() = 0;
    /// Stores the node's state (MayorCommissionStore::save). Throws when the store cannot take it.
    virtual void save(int64_t node, const aoc::world::NodeMayorCommissions& state) = 0;
    /// The node's level, 0 when the levels are not loaded.
    virtual uint8_t node_level(int64_t node) = 0;
    /// The node treasury's copper (0 for an unknown node).
    virtual int64_t treasury_copper(int64_t node) = 0;
    /// A purchase: stores the node's state AND takes `cost` from its treasury in ONE transaction (docs/persistence.md
    /// "Node writes"). Throws, nothing stored and the treasury unchanged, when either fails -- the treasury holds less
    /// than `cost` (AR001), the node is unknown, the store cannot take the state.
    virtual void save_purchase(int64_t node, const aoc::world::NodeMayorCommissions& state, int64_t cost) = 0;
    /// Seconds now on the GameClock.
    virtual double now_seconds() = 0;
    /// One reliable RPC on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
};

class MayorCommissions {
public:
    /// `catalog` and `sink` outlive the component. A `load_all` that throws leaves every node empty and refuses
    /// every purchase for the life of the object (NodePlots' and NodeTaxes' rule: a stored state this server never
    /// read must not be shadowed by one it makes now).
    MayorCommissions(const aoc::world::MayorCommissionCatalog& catalog, IMayorCommissionSink& sink,
                     uint64_t seed = aoc::util::random_seed64());

    /// The node rewards a retiring commission gives its node as boons (`staged_completion`) and, for one that names a war, as a war
    /// token. Without them (null, the default) a finished commission gives none. `rewards` outlives the component.
    void set_node_rewards(const aoc::world::MayorNodeRewardCatalog* rewards) { rewards_ = rewards; }
    /// AOC_MAYOR_WAR_TOKENS (on by default): whether a retiring commission whose node reward names a war (the five War
    /// Preparations) gives its node a token of that war, and `war_tokens()` lists them; off, none is given or listed, and the
    /// stored ones stay. Set apart from the rewards, so it holds when they could not be loaded.
    void set_war_tokens(bool on) { war_tokens_on_ = on; }
    /// Called with the node once a stored change gave it a war token (`adopt` -- a completion, `gm_finish` -- and
    /// `gm_grant_war_token`), after memory took the change: GameServer pushes the node summary, whose AvailableWars lists them,
    /// to the connections that hold it. Not by `give_missing_war_tokens`, which runs before anyone is connected.
    void set_war_tokens_changed(std::function<void(int64_t node)> changed) { war_tokens_changed_ = std::move(changed); }

    /// Once at start, after `set_node_rewards`: the war token of every War Preparations finished before this server gave one
    /// (R15-1, docs/mayor-commissions.md "War tokens"). A finished commission is a cooling entry marked completed, which `retire`
    /// stored with its token at the same `now` (cooldown_end = now + the record's cooldown, granted_at = now): each such entry of a
    /// record whose node reward names a war that no token of that war granted at cooldown_end - cooldown answers is given one,
    /// granted at that time, and the node is stored and logged. The entries last until their cooldown is over and the node is
    /// next advanced (72 h for a War one), so only those still stored are found; `gm_grant_war_token` gives the older ones.
    /// Nothing under AOC_MAYOR_WAR_TOKENS=0, without the rewards or while the stored state is unavailable; a node whose store
    /// fails keeps its state (logged). Returns how many tokens it gave.
    size_t give_missing_war_tokens();

    /// An 804 from a connection whose stored mayor node is `mayor_node` (0: not a mayor): the node's 228. Only the
    /// mayor of a node is answered (an inference, docs/mayor-commissions.md "Inferred"); a refusal is one log line.
    void request_hand(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t mayor_node);

    /// A 750 (parameters at `pos`, ending at absolute bit `bit_count`) from a connection whose stored mayor node is
    /// `mayor_node`: the record must be one this server plays (MayorCommissionCatalog::played), in the node's hand, an active
    /// slot free and the treasury hold the cost. The cost
    /// and how long it runs are the record's own (MayorCommissionCatalog::terms(record): a War one 500000 copper and 24 h,
    /// the rest 50000 and 48 h). Every refusal is one log line and nothing to the client.
    void purchase(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count, size_t pos);

    /// F on the node's Mayoral commission board (CommissionBoard_NodeMayoral, PID OpenMayoralCommissionBoard 6): the node's
    /// running bought commissions (client_list) as a 229 (ClientReceiveMayoralCommissions), which alone opens the client's
    /// Mayoral Commission Board window (docs/mayor-commissions.md "The Mayoral board"), then, when `with_dialog`, the
    /// ordinary board window (190, ClientOpenCommissionBoardDialog) as a probe. One log line says what went. False when the
    /// 229 could not be sent.
    bool open_board(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node, bool with_dialog);
    /// The same with the cards `list` as the caller built them (GameServer sets each card's row reward and
    /// bPlayerAlreadyCompleted on client_list's).
    bool open_board(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node,
                    const std::vector<aoc::protocol::emit::MayoralCommissionClientData>& list, bool with_dialog);

    /// The node's running bought commissions in the board's form (229), from board(): read only, in purchase order, each
    /// with its stored Completions and reward() (the 228's). bPlayerAlreadyCompleted is false here: GameServer sets it per
    /// character, and each card's reward from the quest's row.
    std::vector<aoc::protocol::emit::MayoralCommissionClientData> client_list(int64_t node);

    /// Also retires any active commission found at its count (completions >= MayoralCompletionCount), as `staged_completion` does,
    /// from now: prod stored one at 100/100 before the retirement existed (issue #213). Only records with a row in
    /// design/commissions.json have a known count.
    /// Moves every expired active commission to cooling, for its record's own cooldown (a War one 72 h, the rest 6 h), and
    /// ends every cooling one that is over and every node boon whose time has come.
    void tick();

    /// The node's state as of now, for the tests and the log.
    aoc::world::NodeMayorCommissions state(int64_t node);

    /// What the node's Mayoral Commission Board lists (229, C3; docs/mayor-commissions.md "The Mayoral board"): its bought
    /// commissions still running, in purchase order. Not the hand: a card carries a bought instance's guid, completions and
    /// expiration. Empty for a node whose mayor bought none, and while the stored state is unavailable. Changes nothing.
    std::vector<aoc::world::MayorActiveCommission> board(int64_t node);

    /// A player completed the quest taken from the bought commission `instance` of `node` (C3): the node's state with that
    /// commission's Completions one more, up to `completion_count` (the record's MayoralCompletionCount), for the caller to
    /// store in the transaction that pays the player (MayorCommissionStore::write) and hand to `adopt` after the commit. The
    /// completion that reaches the count retires the commission: it leaves `active` for a cooling entry marked `completed`, ending
    /// one of its record's cooldowns from now, so the board drops the card and the record is dealt again once that has passed;
    /// and the record's node reward (MayorCommissionCatalog::node_reward) puts its modifications on `boons`, each standing its
    /// FNodeModDuration (24 h) from now (a mod the node holds already has its end moved to the later of the two: inferred); a
    /// reward that names a war (War Preparations) adds one token of it to `war_tokens` instead (inferred: one a completion).
    /// Nothing -- the completion counts on no node -- for a commission that no longer runs (expired, completed, or never bought at
    /// `node`), or while the stored state is unavailable. Changes nothing itself.
    std::optional<aoc::world::NodeMayorCommissions> staged_completion(int64_t node, const std::array<uint32_t, 4>& instance,
                                                                      int32_t completion_count);

    /// The node's state as a caller stored it (staged_completion's, once its transaction committed). Each boon and each war token
    /// it adds is one log line; a war token added calls `set_war_tokens_changed`'s callback.
    void adopt(int64_t node, aoc::world::NodeMayorCommissions state);

    /// The boons standing now (not ended), per node, for MayorNodeBoons. Read only; empty while the stored state is unavailable.
    std::map<int64_t, std::vector<aoc::world::MayorNodeBoon>> standing_boons();

    /// The node's war tokens, oldest first, one entry each (the war record, FWarRecordV2): what its node summary lists as
    /// AvailableWars (232, docs/mayor-commissions.md "War tokens"). Read only; empty while the stored state is unavailable and
    /// under AOC_MAYOR_WAR_TOKENS=0. Spent tokens are excluded.
    std::vector<int64_t> war_tokens(int64_t node) const;

    /// Spends one unspent token of `war_record` held by `node` (ServerDeclareNodeWar with bRequireToken=true). Stores the change
    /// before updating memory and pushes AvailableWars via `war_tokens_changed_`. Empty return on success, or why it refused.
    std::string consume_war_token(int64_t node, uint64_t war_record);

    /// What `gm_start` did: the records it started, in order, or why it started none.
    struct GmStart {
        std::vector<uint64_t> started;
        std::string refusal;
    };
    /// `!mayorcom` (C3), as retail's own GM call ServerGMAddAndStartMayoralCommission(int64 NodeGuid, int64 CommissionRecordId)
    /// (546; console `AddAndStartMayoralCommission NodeName CommissionName`) starts one: `record`, which must be of the node's
    /// pool at its level and not running, or -- `record` 0 -- as many of the pool as the node has free slots, drawn at random
    /// from the ones neither running nor cooling that `playable` takes (the records this server has rows for). Each is started
    /// as a 750 starts one (a new guid, its record's expiration term on the GameClock, out of the hand; a named one out of cooling too)
    /// and stored, but no treasury is asked or debited. Nothing changes when it refuses: no slot (a node below Village has
    /// none), none free, a record not in the pool or running, nothing playable to draw, a store that fails or was never read.
    GmStart gm_start(int64_t node, uint64_t record, const std::function<bool(uint64_t)>& playable);

    /// What `gm_finish` did: the records it brought to their count, in order, or why it brought none; the ones running there it
    /// left (no MayoralCompletionCount known: a record with no row), in board order; and the node boons the finished ones gave or
    /// extended, as `state.boons` holds them -- none when their node rewards have no NodeMods (War) or none were set; the war
    /// tokens they gave (one a War Preparations) and how many the node holds now.
    struct GmFinish {
        std::vector<uint64_t> finished;
        std::vector<uint64_t> countless;
        std::vector<aoc::world::MayorNodeBoon> boons;
        std::vector<aoc::world::MayorWarToken> war_tokens;
        size_t war_tokens_held = 0;
        std::string refusal;
    };
    /// `!mayorcom ... done`: retail's GM call ServerGMAddParticipationCompletionToMayoralCommission(NodeGuid, CommissionRecordId,
    /// NumIncreaseBy, bApplyToAllInstances) (555) taken to the count for every instance -- each bought commission running at the
    /// node with a known MayoralCompletionCount gets the completions it lacks and retires as the completion that reaches its count
    /// retires it (`retire`: off the board, cooling as completed, its node reward's modifications on the node for their Duration,
    /// a War Preparations' war token, one log line each from `adopt`). One with no known count stays running (`countless`). Stored as `gm_start` stores. Nothing
    /// changes when it refuses: none runs, none of those running has a known count, the store fails or was never read.
    GmFinish gm_finish(int64_t node);

    /// What `gm_grant_war_token` did: the war of the token it gave and how many the node holds now, or why it gave none.
    struct GmGrant {
        uint64_t war = 0;
        size_t held = 0;
        std::string refusal;
    };
    /// `!mayorcom ... wartoken`: retail's GM call ServerGMGrantNodeWarToken(int64 Node, int64 War) (604; console
    /// `GrantNodeWarToken Node War`) for the one war the node rewards name (GLB_WAR_EVT_TerritoryControl, the War Preparations'):
    /// one token on the node, granted now, stored, logged by `adopt`, and nothing else -- no commission is started, finished or
    /// taken out of cooling. Nothing changes when it refuses: AOC_MAYOR_WAR_TOKENS=0, the node rewards not loaded or naming no
    /// war, the store fails or was never read.
    GmGrant gm_grant_war_token(int64_t node);

private:
    /// The FRewardInstance every captured 228 entry carries (MayorCommissionCatalog::reward; docs/mayor-commissions.md
    /// "Reward"), each item with a fresh guid.
    aoc::protocol::emit::RewardInstance reward();
    /// Moves `active` of `state` to a completed cooling entry for its record's cooldown from `now` and gives the node the boons of
    /// its node reward from `now`, and the war token of one that names a war; erases it from `state.active`.
    void retire(aoc::world::NodeMayorCommissions& state, std::vector<aoc::world::MayorActiveCommission>::iterator active, int64_t now);
    aoc::world::NodeMayorCommissions& advance(int64_t node, int64_t now);
    bool save(int64_t node, const char* what);
    std::array<uint32_t, 4> new_guid();

    const aoc::world::MayorCommissionCatalog& catalog_;
    const aoc::world::MayorNodeRewardCatalog* rewards_ = nullptr;
    bool war_tokens_on_ = true;  // AOC_MAYOR_WAR_TOKENS (set_war_tokens)
    std::function<void(int64_t)> war_tokens_changed_;
    IMayorCommissionSink& sink_;
    std::mt19937_64 random_;
    std::map<int64_t, aoc::world::NodeMayorCommissions> nodes_;
    bool unavailable_ = false;
};

}  // namespace aoc::net
