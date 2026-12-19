#pragma once
// Becoming, being and ceasing to be a citizen, through the Citizenship Manager (docs/citizenship.md): the dialogue's
// two ActionResponses open the application / the renouncement warning (261 / 263), the client's 836 / 778 / 522 are
// answered with the toast, the voucher callout and the success or rejection, and 862 gets the citizen's own 209.
//
// The service never touches a socket, a database or the inventory: the stored node row, the vouchers, the sends and
// the clock go through ICitizenshipSink, which GameServer implements with a private nested relay, the way
// NodeLevelService reaches INodeLevelSink. Connections are named by their client key. Every call is made with the
// server's client_mu_ held.
#include "features/accounts/data/development_account.h"  // per_account's reader: the development account's spellings
#include "features/citizenship/data/citizenship_rules.h"
#include "features/nodes/wire/citizenship_window_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "storage/postgres/character_state_store.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net::world_state {

/// The connection's character as the dues window names it.
struct CitizenIdentity {
    aoc::protocol::emit::CitizenshipGuid guid{};
    std::string name;
};

/// A citizenship another character of the connection's account holds (CitizenshipService::account_refusal).
struct AccountCitizenship {
    std::string character;  // its name
    int64_t node = 0;       // its citizen node
    std::string node_name;  // the node's display name (CityNodeRecord::label), for the refusal's words
};

class ICitizenshipSink {
public:
    virtual ~ICitizenshipSink() = default;

    /// The character's stored node row (all zeros for one that has none).
    virtual aoc::storage::pg::NodeRoles roles(const std::string& client_key) = 0;
    /// The database first; false when it could not be written (nothing changed then).
    virtual bool save_roles(const std::string& client_key, const aoc::storage::pg::NodeRoles& roles) = 0;
    /// The citizens of `node` still there who joined before `join_order` (the live position is one more).
    virtual int32_t citizens_before(int64_t node, int64_t join_order) = 0;
    /// The highest level among the account's characters (the dues' LevelImpact input, docs/citizenship.md section 5).
    virtual int32_t highest_account_level(const std::string& client_key) = 0;
    virtual int32_t character_level(const std::string& client_key) = 0;
    virtual std::optional<CitizenIdentity> identity(const std::string& client_key) = 0;
    /// TaxVouchers in the character's inventory.
    virtual int32_t vouchers_held(const std::string& client_key) = 0;
    /// The row and `vouchers` TaxVouchers taken from the character in ONE transaction (docs/persistence.md "Node
    /// writes"): the citizen is made and the fee paid, or dues are fulfilled and the period marked paid, or nothing
    /// changed. With `join_node` != 0 the node's next join_order is taken from its counter in that same transaction
    /// and handed to `build`, which returns the row to store (a failed join gives the number back); otherwise
    /// `build` gets 0. On success the client's inventory is told (the 236) and the row stored is returned; nullopt
    /// when anything failed -- not held after all, a stale inventory, the database refusing -- with nothing stored.
    virtual std::optional<aoc::storage::pg::NodeRoles> store_roles_with_vouchers(
            const std::string& client_key, int64_t join_node, int32_t vouchers,
            const std::function<aoc::storage::pg::NodeRoles(int64_t join_order)>& build) = 0;
    /// One reliable RPC on the connection's PlayerController channel; false when it could not be sent.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field_index,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A free-text callout (the trade callout of trading.inl); false when it could not be queued.
    virtual bool send_callout(const std::string& client_key, const std::string& text) = 0;
    /// An OwnerInfo property stream (OwnerInfoCodec::citizenship_properties) for the connection's own pawn.
    virtual bool send_owner_info(const std::string& client_key, const aoc::protocol::emit::BunchWriter& properties) = 0;
    /// Unix seconds now (the wire's dues and cooldown dates are unix, docs/citizenship.md sections 4 and 5).
    virtual int64_t now_unix() = 0;
};

class CitizenshipService {
public:
    /// What a mayor is told who renounces. NOT retail: no capture has a mayor renouncing and the client has no gate
    /// for it (docs/citizenship.md section 4), so the server refuses in its own words, through the free-text callout.
    static constexpr const char* kMayorCannotRenounce = "A mayor cannot renounce citizenship of their node.";
    /// What a character is told whose account's other characters could not be read (account_refusal).
    static constexpr const char* kAccountUnreadable =
        "Your account's other characters could not be checked for their citizenship. Please try again later.";

    /// Both outlive the service.
    CitizenshipService(const aoc::world::CitizenshipRules& rules, ICitizenshipSink& sink) : rules_(rules), sink_(sink) {}

    /// A dialogue's ActionResponse at the Manager of `node` (`npc` its FGuid, zero when unknown): the add id answers
    /// 261 (cost, first due date, vendor) and remembers the node the application may name -- or, when the account
    /// keeps the character out of `node` (account_refusal), the callout instead, before any voucher is bought; the
    /// remove id answers 263. False for any other id.
    bool on_action_response(const std::string& client_key, uint64_t response_id, int64_t node,
                            const aoc::protocol::emit::CitizenshipGuid& npc);

    /// 836: refused with 132 unless the character is a citizen nowhere (a mayor is one), the application is for
    /// the node the dialogue offered, the cooldown is over, the level reaches the minimum, the vouchers cover the
    /// fee and the account allows the node (account_refusal: then a callout says why, beside the 132). A success is
    /// 264, the vouchers' 236 and callout, 133 and the OwnerInfo; the row and the vouchers are stored in one
    /// transaction before any of it. Returns whether it succeeded.
    bool on_application(const std::string& client_key, int64_t node);

    /// One town per account (AOC_CITIZENSHIP_PER_ACCOUNT, docs/citizenship.md section 8; the user's rule of
    /// 2026-11-01, not retail's -- retail's data keeps a citizenship per character and says nothing of an account
    /// limit): while any other character of the account is a citizen of a node, a character may become a citizen only
    /// of that node. An account that already holds two towns (made before the rule) keeps both and may join either,
    /// never a third. Nothing is revoked. The refusal in plain words, or nothing when `node` is allowed; the add
    /// dialogue (on_action_response) and 836 both ask it. Off (no reader set, the default): nothing is refused, as before.
    std::optional<std::string> account_refusal(const std::string& client_key, int64_t node);
    /// The citizenships of the OTHER characters of the connection's account, as stored now: one entry per character that
    /// is a citizen (a mayor is one); none for an account of one character, and none on the shared development account
    /// in either spelling (accounts::development_or_no_account), where each character counts as its own account (as the
    /// elections count it). Nullopt when they cannot be read.
    using AccountCitizenships = std::function<std::optional<std::vector<AccountCitizenship>>(const std::string& client_key)>;
    /// GameServer sets it when AOC_CITIZENSHIP_PER_ACCOUNT is on (citizenship.inl); empty turns the rule off.
    void per_account(AccountCitizenships read) { account_citizenships_ = std::move(read); }

    /// 778: a citizen of `node` who is not its mayor is removed -- 264 (renouncing), the OwnerInfo with the cooldown
    /// end -- and keeps only the cooldown. A mayor is refused with a callout (kMayorCannotRenounce) unless
    /// allow_mayor_renounce is set; anything else is ignored.
    bool on_remove_citizen(const std::string& client_key, int64_t node);

    /// With the mayoral elections on (features/elections, docs/mayor-elections.md section 4, "loses citizenship"), a
    /// mayor renounces like any citizen: the office goes with the citizenship (both columns, one save), and `left` is
    /// told the node once the 264 and the OwnerInfo are out -- OwnerInfo's MayorNode, the node table's Mayor and an
    /// unscheduled election are its. Empty (the default, and with the elections off): a mayor is refused as before.
    using MayorLeft = std::function<void(const std::string& client_key, int64_t node)>;
    void allow_mayor_renounce(MayorLeft left) { mayor_left_ = std::move(left); }

    /// 522: the dues of the current period. Refused with 134 for a non-citizen, an already paid period or too few
    /// vouchers; the amount is the server's, not the client's. A success is the 236, the callout and 135.
    bool on_pay_dues(const std::string& client_key);

    /// 862 for a citizen: the dues window; nullopt for a character without a citizenship.
    std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> window(const std::string& client_key);

    /// The connection is gone: its pending application.
    void forget(const std::string& client_key) { offered_.erase(client_key); }

    /// The dues of this period as the row stands at `now`: the stored snapshot (the late fee on top while overdue)
    /// and whether the period is paid or overdue. `roles` is a row as `current` returns it.
    struct Standing {
        aoc::world::CitizenshipRules::Dues dues;
        int32_t required = 0;
        bool overdue = false;
        bool paid = false;
    };
    Standing standing(const aoc::storage::pg::NodeRoles& roles, int64_t now) const;
    /// The citizen's CitizenshipRank now: one more than the citizens before them (rank = position, so it compacts
    /// when an earlier one leaves) or the join number itself (rank = join_order).
    int32_t live_rank(const aoc::storage::pg::NodeRoles& roles);

private:
    /// The account's highest level, read from the sink once per call (the first user fills it; a read is a
    /// database round trip) and shared by every step of that call.
    using AccountLevel = std::optional<int32_t>;
    int32_t highest_level(const std::string& client_key, AccountLevel& memo);
    /// Takes the dues snapshot into `roles` from the configured level and rank.
    void take_snapshot(const std::string& client_key, aoc::storage::pg::NodeRoles& roles, AccountLevel& account);
    /// The row at `now`, stored when it changed: a paid period whose due date has passed rolls over (the due date
    /// advances, the payment resets, the snapshot is retaken); a citizen without a snapshot gets one; with
    /// snapshot = live it is retaken on every read.
    aoc::storage::pg::NodeRoles current(const std::string& client_key, int64_t now, AccountLevel& account);
    /// A new period: the next due date, unpaid, a fresh snapshot.
    void start_period(const std::string& client_key, aoc::storage::pg::NodeRoles& roles, int64_t now,
                      AccountLevel& account);

    const aoc::world::CitizenshipRules& rules_;
    ICitizenshipSink& sink_;
    std::map<std::string, int64_t> offered_;
    MayorLeft mayor_left_;
    AccountCitizenships account_citizenships_;  // per_account; empty: one town per account is off
};

}  // namespace aoc::net::world_state
