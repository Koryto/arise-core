#include "features/citizenship/net/citizenship_service.h"

#include "features/citizenship/wire/citizenship_rpc_codec.h"
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/vendor_codec.h"

#include <algorithm>

namespace aoc::net::world_state {

using aoc::protocol::emit::CitizenshipRpcCodec;
using aoc::protocol::emit::OwnerInfoCodec;
using aoc::protocol::emit::VendorCodec;
using aoc::storage::pg::NodeRoles;

namespace {
// EPropertyOwnershipState as every captured 209 carries it (2), docs/citizenship.md section 5.
constexpr uint8_t kPropertyOwnershipState = 2;

// "A", "A or B", "A, B or C" (`last` " and " for "A and B").
std::string listed(const std::vector<std::string>& names, const char* last = " or ") {
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) out += (i == 0 ? "" : i + 1 == names.size() ? last : ", ") + names[i];
    return out;
}
}  // namespace

std::optional<std::string> CitizenshipService::account_refusal(const std::string& client_key, int64_t node) {
    if (!account_citizenships_) return std::nullopt;
    const auto others = account_citizenships_(client_key);
    if (!others) return std::string(kAccountUnreadable);  // a rule that cannot be checked is not waived
    if (others->empty()) return std::nullopt;
    // The account's towns, in the order the characters came; joining one of them is allowed (an account that held two
    // before the rule keeps both).
    std::vector<int64_t> towns;
    std::vector<std::string> names;
    for (const auto& other : *others) {
        if (other.node == node) return std::nullopt;
        if (std::find(towns.begin(), towns.end(), other.node) != towns.end()) continue;
        towns.push_back(other.node);
        names.push_back(other.node_name);
    }
    const auto& first = others->front();
    const std::string who = others->size() == 1
        ? "Your other character " + first.character + " is a citizen of " + names.front() + "."
        : "Your other characters are citizens of " + listed(names, " and ") + ".";
    return who + " All the characters of an account must be citizens of the same node, so this character may only become a"
                 " citizen of " + listed(names) + ".";
}

int32_t CitizenshipService::live_rank(const NodeRoles& roles) {
    if (rules_.rank_mode == aoc::world::CitizenshipRules::RankMode::JoinOrder)
        return static_cast<int32_t>(roles.join_order);
    return roles.join_order > 0 ? 1 + sink_.citizens_before(roles.citizen, roles.join_order) : 0;
}

int32_t CitizenshipService::highest_level(const std::string& client_key, AccountLevel& memo) {
    if (!memo) memo = sink_.highest_account_level(client_key);
    return *memo;
}

void CitizenshipService::take_snapshot(const std::string& client_key, NodeRoles& roles, AccountLevel& account) {
    const bool own = rules_.level_mode == aoc::world::CitizenshipRules::LevelMode::Character;
    const int32_t level = own ? sink_.character_level(client_key) : highest_level(client_key, account);
    const auto dues = rules_.dues(level, live_rank(roles));
    roles.level_impact = dues.level_impact;
    roles.rank_impact = dues.rank_impact;
    roles.dues_required = dues.required;
}

void CitizenshipService::start_period(const std::string& client_key, NodeRoles& roles, int64_t now,
                                      AccountLevel& account) {
    roles.dues_due_at = rules_.next_due(now);
    roles.dues_paid = 0;
    take_snapshot(client_key, roles, account);
}

NodeRoles CitizenshipService::current(const std::string& client_key, int64_t now, AccountLevel& account) {
    const NodeRoles stored = sink_.roles(client_key);
    if (stored.citizen == 0) return stored;
    NodeRoles roles = stored;
    if (roles.dues_paid > 0 && roles.dues_due_at != 0 && now >= roles.dues_due_at)
        start_period(client_key, roles, now, account);  // a paid period whose due date has passed is over
    else if (roles.dues_required == 0 || rules_.snapshot == aoc::world::CitizenshipRules::Snapshot::Live)
        take_snapshot(client_key, roles, account);
    if (!(roles == stored)) sink_.save_roles(client_key, roles);  // ponytail: a failed write retries on the next read
    return roles;
}

CitizenshipService::Standing CitizenshipService::standing(const NodeRoles& roles, int64_t now) const {
    Standing out;
    out.dues.level_impact = roles.level_impact;
    out.dues.rank_impact = roles.rank_impact;
    out.dues.non_property_owner_impact = rules_.non_property_owner_impact;
    out.dues.required = roles.dues_required;
    out.paid = roles.dues_paid > 0;
    out.overdue = !out.paid && roles.dues_due_at != 0 && now >= roles.dues_due_at;
    out.required = out.dues.required + (out.overdue ? rules_.late_fee : 0);
    return out;
}

bool CitizenshipService::on_action_response(const std::string& client_key, uint64_t response_id, int64_t node,
                                            const aoc::protocol::emit::CitizenshipGuid& npc) {
    if (response_id == rules_.add_response_id) {
        // The account's town is the only one this character may join: told now, before a voucher is bought for nothing.
        if (const auto refusal = account_refusal(client_key, node)) {
            offered_.erase(client_key);
            sink_.send_callout(client_key, *refusal);
            return true;
        }
        aoc::protocol::emit::AddNodeCitizenshipDialog dialog;
        dialog.node = node;
        dialog.citizenship_cost = rules_.fee_vouchers;
        dialog.dues_due_time = rules_.next_due(sink_.now_unix());
        dialog.interaction_npc = npc;
        dialog.vendor_def = static_cast<int64_t>(rules_.vendor_def);
        offered_[client_key] = node;
        sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kAddDialog, CitizenshipRpcCodec::add_dialog(dialog));
        return true;
    }
    if (response_id == rules_.remove_response_id) {
        // A mayor's renouncement is refused before the warning: the 263 would lead to a 778 that cannot succeed (unless
        // the elections let a mayor renounce, allow_mayor_renounce).
        if (sink_.roles(client_key).mayor != 0 && !mayor_left_) {
            sink_.send_callout(client_key, kMayorCannotRenounce);
            return true;
        }
        sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kRenouncementWarning,
                                  CitizenshipRpcCodec::renouncement_warning());
        return true;
    }
    return false;
}

bool CitizenshipService::on_application(const std::string& client_key, int64_t node) {
    const auto reject = [&] {
        sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kApplicationRejection,
                                  CitizenshipRpcCodec::application_rejection());
        return false;
    };
    const auto offer = offered_.find(client_key);
    if (node == 0 || offer == offered_.end() || offer->second != node) return reject();
    const NodeRoles before = sink_.roles(client_key);
    const int64_t now = sink_.now_unix();
    if (before.citizen != 0 || before.mayor != 0) return reject();  // one settlement at a time; a mayor is a citizen
    if (now < before.cooldown_end) return reject();
    if (sink_.character_level(client_key) < rules_.min_level) return reject();
    if (sink_.vouchers_held(client_key) < rules_.fee_vouchers) return reject();
    // Checked again here, not only at the dialogue: another character of the account may have joined since.
    if (const auto refusal = account_refusal(client_key, node)) {
        sink_.send_callout(client_key, *refusal);
        return reject();
    }

    // The citizen and the fee in ONE transaction: the join_order comes from the node's counter inside it, so the
    // dues snapshot (which reads the rank) is taken from the number this join really gets.
    AccountLevel account;
    const auto joined = sink_.store_roles_with_vouchers(client_key, node, rules_.fee_vouchers, [&](int64_t join_order) {
        NodeRoles after;
        after.citizen = node;
        after.dues_due_at = rules_.next_due(now);
        after.join_order = join_order;
        take_snapshot(client_key, after, account);
        return after;
    });
    if (!joined) return reject();
    offered_.erase(offer);
    // The order retail sends them in (npc_sherrif_become_citizen f179, f180).
    sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kToast, CitizenshipRpcCodec::toast(node, false));
    sink_.send_controller_rpc(client_key, VendorCodec::kClientShowCurrencyCallout,
                              VendorCodec::currency_callout_parameters(rules_.tax_receipts_tier, -rules_.fee_vouchers));
    sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kApplicationSuccessful,
                              CitizenshipRpcCodec::application_successful(rules_.fee_vouchers));
    sink_.send_owner_info(client_key, OwnerInfoCodec::citizenship_properties(node, std::nullopt));
    return true;
}

bool CitizenshipService::on_remove_citizen(const std::string& client_key, int64_t node) {
    const NodeRoles before = sink_.roles(client_key);
    if (before.mayor != 0 && !mayor_left_) {  // a stray 778 from a mayor gets the same answer as the dialogue
        sink_.send_callout(client_key, kMayorCannotRenounce);
        return false;
    }
    if (node == 0 || before.citizen != node) return false;
    const int64_t cooldown_end = sink_.now_unix() + rules_.renounce_cooldown_seconds;
    NodeRoles after;
    // A 0 s cooldown leaves nothing to keep: the end is the send time, already past.
    if (rules_.renounce_cooldown_seconds > 0) after.cooldown_end = cooldown_end;
    if (!sink_.save_roles(client_key, after)) return false;
    sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kToast, CitizenshipRpcCodec::toast(node, true));
    sink_.send_owner_info(client_key, OwnerInfoCodec::citizenship_properties(0, cooldown_end));
    if (before.mayor != 0 && mayor_left_) mayor_left_(client_key, before.mayor);  // the office went with it
    return true;
}

bool CitizenshipService::on_pay_dues(const std::string& client_key) {
    const auto reject = [&] {
        sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kDuesRejection, CitizenshipRpcCodec::dues_rejection());
        return false;
    };
    const int64_t now = sink_.now_unix();
    const NodeRoles stored = sink_.roles(client_key);
    if (stored.citizen == 0) return reject();
    AccountLevel account;
    NodeRoles roles = current(client_key, now, account);
    const auto owed = standing(roles, now);
    if (owed.paid) return reject();  // this period is paid
    if (sink_.vouchers_held(client_key) < owed.required) return reject();

    if (owed.overdue) {  // an overdue payment settles the past period; the next one starts unpaid
        start_period(client_key, roles, now, account);
    } else {
        roles.dues_paid = owed.required;  // paid ahead: the period rolls over at its due date
    }
    // The vouchers and the period marked paid in ONE transaction: neither is stored without the other.
    if (!sink_.store_roles_with_vouchers(client_key, 0, owed.required, [&](int64_t) { return roles; })) return reject();
    // The order retail sends them in (aoc_character_node_pay_taxes_20 f226).
    sink_.send_controller_rpc(client_key, VendorCodec::kClientShowCurrencyCallout,
                              VendorCodec::currency_callout_parameters(rules_.tax_receipts_tier, -owed.required));
    sink_.send_controller_rpc(client_key, CitizenshipRpcCodec::kDuesSuccessful,
                              CitizenshipRpcCodec::dues_successful(owed.required));
    return true;
}

std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> CitizenshipService::window(
        const std::string& client_key) {
    const auto who = sink_.identity(client_key);
    const int64_t now = sink_.now_unix();
    if (sink_.roles(client_key).citizen == 0 || !who) return std::nullopt;
    AccountLevel account;
    const NodeRoles roles = current(client_key, now, account);
    const int32_t level = sink_.character_level(client_key);
    const auto state = standing(roles, now);
    aoc::protocol::emit::CitizenshipCharacterBlock character;
    character.guid = who->guid;
    character.name = who->name;
    character.dues_paid = roles.dues_paid;
    character.dues_required = state.required;
    character.level_impact = state.dues.level_impact;
    character.rank_impact = state.dues.rank_impact;
    character.non_property_owner_impact = state.dues.non_property_owner_impact;
    character.dues_overdue = state.overdue;
    character.citizenship_rank = live_rank(roles);
    character.player_level = level;
    character.highest_character_level = highest_level(client_key, account);
    character.property_ownership_state = kPropertyOwnershipState;
    aoc::protocol::emit::CitizenshipDues dues;
    dues.due = roles.dues_due_at;
    dues.overdue = rules_.late_fees_due(roles.dues_due_at);
    dues.flag = 0;  // CitizenshipDuesState 0 in every captured citizen 209
    return aoc::protocol::emit::CitizenshipWindowCodec::citizen_window(std::move(character), dues);
}

}  // namespace aoc::net::world_state
