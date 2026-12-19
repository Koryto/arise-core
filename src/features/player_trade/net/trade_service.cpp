#include "features/player_trade/net/trade_service.h"

#include "features/anticheat/data/suspect.h"
#include "features/player_trade/data/trade_rules.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/group_update_codec.h"

#include <algorithm>
#include <cmath>
#include <fmt/format.h>
#include <iterator>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace aoc::player_trade {

namespace {

using aoc::protocol::emit::guid_text;
using Rpc = TradeRpcCodec;

/// The zero guid is a parameter that was not written (trade_rpc_codec.h:59-60), and no player and no trade has it.
bool is_zero(const Guid& guid) { return guid == Guid{}; }

/// Whether two offers name the same items and the same copper. Not TradeItems::operator==, which includes Version (trade_rpc_codec.h:83-91): the client counts a
/// Version up with each update it sends, so the same offer sent again is not equal to the one before it.
bool same_offer(const TradeItems& a, const TradeItems& b) { return a.items == b.items && a.copper == b.copper; }

/// The SDK's spelling (client type layout), for a log line.
const char* name_of(TradeRequestResponse response) {
    switch (response) {
        case TradeRequestResponse::Accept: return "ACCEPT";
        case TradeRequestResponse::Decline: return "DECLINE";
        case TradeRequestResponse::PlayerNotFound: return "PLAYER_NOT_FOUND";
        case TradeRequestResponse::Timeout: return "TIMEOUT";
        case TradeRequestResponse::Busy: return "BUSY";
        case TradeRequestResponse::Reject: return "REJECT";
        case TradeRequestResponse::RejectDistance: return "REJECT_DISTANCE";
        case TradeRequestResponse::RejectCorrupted: return "REJECT_CORRUPTED";
    }
    return "?";
}

const char* name_of(StoreAnswer answer) {
    switch (answer) {
        case StoreAnswer::Stored: return "stored";
        case StoreAnswer::NoFunds: return "no funds";
        case StoreAnswer::Stale: return "stale inventory";
        case StoreAnswer::Failed: return "failed";
    }
    return "?";
}

/// Whether less than kLockCooldown has passed from `since` to `now` (docs/player-trade.md:2811-2833). Equality passes. Nothing to count from starts no cooldown.
bool within_cooldown(const std::optional<TradeService::Clock::time_point>& since, TradeService::Clock::time_point now) { return since && now - *since < kLockCooldown; }

/// A [Suspect] line (docs/player-trade.md:3493-3506). An honest client can race an ending or a timeout and send one of these, so the count is no proof of a cheat.
void suspect(const std::string& client_key, const std::string& detail) {
    aoc::anticheat::report(aoc::anticheat::Kind::player_trade, client_key, detail);
}

/// The first of the two players that is Corrupted, or null when neither is (docs/player-trade.md:2605-2607, :2681-2682).
const ITradeSink::Player* first_corrupted(ITradeSink& sink, const ITradeSink::Player& a, const ITradeSink::Player& b) {
    return sink.corrupted(a.key) ? &a : sink.corrupted(b.key) ? &b : nullptr;
}

/// What makes a request or an answer REJECT_DISTANCE besides combat, in words for the log; nullopt when nothing does (docs/player-trade.md:2619-2620, :2679-2681):
/// either player is dead, either has no position, or the two are more than 10 m apart, measured in 3D between the two positions in cm squared against
/// kRequestMostSquaredDistance (equality passes).
std::optional<std::string> out_of_reach(const ITradeSink::Player& a, const ITradeSink::Standing& a_at, const ITradeSink::Player& b, const ITradeSink::Standing& b_at) {
    if (a_at.dead) return fmt::format("{} is dead", a.name);
    if (b_at.dead) return fmt::format("{} is dead", b.name);
    if (!a_at.position) return fmt::format("the server holds no position of {}", a.name);
    if (!b_at.position) return fmt::format("the server holds no position of {}", b.name);
    const double dx = (*a_at.position)[0] - (*b_at.position)[0];
    const double dy = (*a_at.position)[1] - (*b_at.position)[1];
    const double dz = (*a_at.position)[2] - (*b_at.position)[2];
    const double squared = dx * dx + dy * dy + dz * dz;
    // Negated, so that a distance which is no number (a position of NaN) is refused as a distance too far is, and not let through by a comparison that is false both ways.
    if (!(squared <= kRequestMostSquaredDistance))
        return fmt::format("{} and {} are {:.1f} m apart, and the most is {:.0f} m", a.name, b.name, std::sqrt(squared) / 100.0, std::sqrt(kRequestMostSquaredDistance) / 100.0);
    return std::nullopt;
}

/// A callout to send with a refusal: to which connection, with which text.
struct Callout {
    std::string key, text;
};

/// What a failed check of an answer makes of it: the value of the 211, the words for the log, and the callouts that go with it (probation's).
struct AnswerRefusal {
    TradeRequestResponse response;
    std::string why;
    std::vector<Callout> callouts;
};

/// A refusal because an account is on probation (ITradeSink::probation), checked last: REJECT, the player whose account it is told why, the other told the neutral text. Both
/// on probation: each told its own. nullopt when neither is.
std::optional<AnswerRefusal> probation_refusal(ITradeSink& sink, const ITradeSink::Player& a, const ITradeSink::Player& b) {
    const auto text_a = sink.probation(a.key);
    const auto text_b = sink.probation(b.key);
    if (!text_a && !text_b) return std::nullopt;
    AnswerRefusal refusal{TradeRequestResponse::Reject, fmt::format("{} is on probation", (text_a ? a : b).name), {}};
    refusal.callouts.push_back({a.key, text_a ? *text_a : std::string(kProbationPartnerCalloutText)});
    refusal.callouts.push_back({b.key, text_b ? *text_b : std::string(kProbationPartnerCalloutText)});
    return refusal;
}

/// The check of an answer (813) that matches a pending request, whatever its value (docs/player-trade.md:2677-2698, decided 2026-10-24): either player Corrupted is
/// REJECT_CORRUPTED, which replaces REJECT_DISTANCE, and otherwise either player in combat or dead, without a position, or too far is REJECT_DISTANCE. Busy is not
/// tested, as in retail's copy of the 813. nullopt when the answer stands.
std::optional<AnswerRefusal> answer_refusal(ITradeSink& sink, const ITradeSink::Player& asker, const ITradeSink::Player& asked) {
    if (const auto* bad = first_corrupted(sink, asker, asked)) return AnswerRefusal{TradeRequestResponse::RejectCorrupted, fmt::format("{} is Corrupted", bad->name), {}};
    const ITradeSink::Standing asker_at = sink.standing(asker.key);
    const ITradeSink::Standing asked_at = sink.standing(asked.key);
    if (asker_at.in_combat || asked_at.in_combat)
        return AnswerRefusal{TradeRequestResponse::RejectDistance, fmt::format("{} is in combat", (asker_at.in_combat ? asker : asked).name), {}};
    if (auto apart = out_of_reach(asker, asker_at, asked, asked_at)) return AnswerRefusal{TradeRequestResponse::RejectDistance, std::move(*apart), {}};
    return probation_refusal(sink, asker, asked);
}

}  // namespace

// ---- The wire ----

void TradeService::on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    switch (field) {
        case Rpc::kServerRequestTrade:
            if (const auto target = Rpc::read_server_request_trade(data, end, pos)) return request(client_key, *target);
            break;
        case Rpc::kServerRequestTradeResponse:
            if (const auto response = Rpc::read_server_request_trade_response(data, end, pos)) return answer(client_key, response->requester, response->response);
            break;
        case Rpc::kServerUpdateTradeItems:
            if (const auto update = Rpc::read_server_update_trade_items(data, end, pos)) return offer(client_key, update->trade, update->items);
            break;
        case Rpc::kServerUpdateTradeTransaction:
            if (const auto update = Rpc::read_server_update_trade_transaction(data, end, pos))
                return transaction(client_key, update->partner, update->trade, update->request);
            break;
        default: return;
    }
    spdlog::warn("[PlayerTrade] {} from {}, {} bits, does not decode: dropped", field, client_key, end - pos);
}

std::optional<TradeService::Player> TradeService::seated(const std::string& client_key, uint32_t field) {
    auto player = sink_.player_by_key(client_key);
    if (!player || is_zero(player->guid)) {
        spdlog::warn("[PlayerTrade] {} from {} ignored: no seated player with a character guid on that connection", field, client_key);
        return std::nullopt;
    }
    return player;
}

bool TradeService::busy(const std::string& client_key) const {
    return std::any_of(requests_.begin(), requests_.end(), [&](const Request& pending) { return pending.has(client_key); }) ||
           std::any_of(trades_.begin(), trades_.end(), [&](const Trade& trade) { return trade.index_of(client_key) != Trade::kNobody; });
}

std::optional<TradeService::View> TradeService::view_of(const std::string& client_key) const {
    // A player is in one request or one trade at most (docs/player-trade.md:2614-2615), so the first that has the connection is the answer.
    for (const Trade& trade : trades_) {
        const size_t mine = trade.index_of(client_key);
        if (mine == Trade::kNobody) continue;
        const Member& self = trade.members[mine];
        const Member& other = trade.members[1 - mine];
        View view;
        view.kind = View::Kind::Trading;
        view.self = self.player;
        view.other = other.player;
        view.trade = trade.guid;
        view.self_state = self.state;
        view.other_state = other.state;
        view.self_offer = self.offer;
        view.other_offer = other.offer;
        view.settled = trade.completing;
        return view;
    }
    for (const Request& pending : requests_) {
        if (!pending.has(client_key)) continue;
        const bool asking = pending.requester.key == client_key;
        View view;
        view.kind = asking ? View::Kind::Asking : View::Kind::Asked;
        view.self = asking ? pending.requester : pending.target;
        view.other = asking ? pending.target : pending.requester;
        return view;
    }
    return std::nullopt;
}

bool TradeService::trade_in_progress(const std::string& client_key) const {
    // The flag is on for the target of a pending request (from its 251) and for both players of a trade, until the request or the trade ends (docs/player-trade.md:3236-3241).
    // The registry is changed before the sink is told on every path (request, open, answer, end_trade, tick, leave), so the two lists are the flag. A member whose connection
    // went away after the swap was stored stays in its trade until P2 with its flag already 0 (`leave`), so `gone` does not count.
    return std::any_of(requests_.begin(), requests_.end(), [&](const Request& pending) { return pending.target.key == client_key; }) ||
           std::any_of(trades_.begin(), trades_.end(), [&](const Trade& trade) {
               const size_t mine = trade.index_of(client_key);
               return mine != Trade::kNobody && !trade.members[mine].gone;
           });
}

bool TradeService::offered(const std::string& client_key, std::string_view id) const {
    // An id that CharacterGuidCodec::parse refuses -- not 32 hex digits, or all zero -- is nobody's, whatever the offer holds (the check is the parse itself, not the length).
    const auto words = aoc::protocol::emit::CharacterGuidCodec::parse(id);
    return words && offered(client_key, *words);
}

bool TradeService::offered(const std::string& client_key, const Guid& id) const {
    // A connection is in one trade at most (`busy` refuses a request for one that is in a request or a trade), so the first trade that has it and has not lost it is the answer. The offer is the last
    // accepted one (Member::offer): a refused 1010 stored nothing, and an accepted one replaced it whole. The ids in it are parsed as the id asked about is, so that the case of a
    // hex digit does not decide; an offered item whose id does not parse (the zero guid, "") matches nothing, because parse never answers the zero words. So the zero guid asked about
    // matches nothing either, and needs no check of its own.
    for (const Trade& trade : trades_) {
        const size_t mine = trade.index_of(client_key);
        if (mine == Trade::kNobody || trade.members[mine].gone) continue;
        const auto& items = trade.members[mine].offer.items;
        return std::any_of(items.begin(), items.end(), [&](const auto& item) { return aoc::protocol::emit::CharacterGuidCodec::parse(item.instance.id) == id; });
    }
    return false;
}

std::list<TradeService::Trade>::iterator TradeService::trade_named(const std::string& client_key, const Guid& trade_guid, const Guid* partner, uint32_t field) {
    const auto found = std::find_if(trades_.begin(), trades_.end(), [&](const Trade& trade) { return trade.index_of(client_key) != Trade::kNobody; });
    if (found == trades_.end()) {
        suspect(client_key, fmt::format("{} for trade {} from a connection that is in no trade", field, guid_text(trade_guid)));
        return trades_.end();
    }
    // 78 of 78 captured 1010 and 1011 carry the trade's guid, and 29 of 29 1011 name the partner (docs/player-trade.md:2702-2706).
    if (is_zero(trade_guid) || trade_guid != found->guid) {
        suspect(client_key, fmt::format("{} names trade {} but this connection is in trade {}", field, guid_text(trade_guid), guid_text(found->guid)));
        return trades_.end();
    }
    if (partner) {
        const Guid& expected = found->members[1 - found->index_of(client_key)].player.guid;
        if (is_zero(*partner) || *partner != expected) {
            suspect(client_key, fmt::format("{} of trade {} names {} as the partner, not {}", field, guid_text(found->guid), guid_text(*partner), guid_text(expected)));
            return trades_.end();
        }
    }
    return found;
}

Side TradeService::side_of(const Player& player, const TradeItems& offer) const {
    Side side;
    side.character_id = player.character_id;
    side.class_name = player.class_name;
    side.backpack_capacity = backpack_capacity_;
    side.copper = offer.copper;
    side.account_id = player.account_id;
    side.items.reserve(offer.items.size());
    // The quantity of an offered item is the OUTER one of the wire state, not instance.quantity (trade_settlement.h:56-58).
    for (const auto& item : offer.items)
        side.items.push_back(OfferedItem{item.instance.id, item.quantity, item.instance.variant.item_id, item.quality, item.creation_time});
    return side;
}

void TradeService::tell_both(const Trade& trade, uint32_t field, const BunchWriter& parameters) {
    for (const Member& member : trade.members) sink_.send_controller_rpc(member.player.key, field, parameters);
}

const char* TradeService::state_name(State state) {
    switch (state) {
        case State::Opened: return "OPENED";
        case State::Locked: return "LOCKED";
        case State::Confirmed: return "TRADE_CONFIRMED";
    }
    return "?";
}

// ---- A request (812) ----

void TradeService::request(const std::string& client_key, const Guid& target_guid) {
    const auto me = seated(client_key, Rpc::kServerRequestTrade);
    if (!me) return;
    // The target is found by its guid among every seated connection, the bot included; none matches the zero guid or the requester's own (docs/player-trade.md:2589-2592, :2601-2605).
    std::optional<Player> target;
    if (!is_zero(target_guid) && target_guid != me->guid) target = sink_.player_by_guid(target_guid);
    if (target && target->key == me->key) target.reset();
    // Refused with a 211 naming the guid the 812 carried; which value goes with which condition is a choice (docs/player-trade.md:2601-2608), checked in this order
    // (decided 2026-10-24, :2616-2622): PLAYER_NOT_FOUND, BUSY -- a request or a trade of either player, or either player in combat -- REJECT_CORRUPTED, and
    // REJECT_DISTANCE for either player dead or without a position or the two more than 10 m apart. Nothing else changes, no flag included. One request or trade per
    // player (:2614-2615). A Corrupted requester is refused as a Corrupted target is (decided 2026-10-20, :2605-2607).
    if (!target) return refuse(*me, target_guid, TradeRequestResponse::PlayerNotFound, "no one connected has that guid, or it is the requester's own");
    const ITradeSink::Standing mine = sink_.standing(me->key);
    const ITradeSink::Standing theirs = sink_.standing(target->key);
    if (busy(me->key) || busy(target->key))
        return refuse(*me, target_guid, TradeRequestResponse::Busy, fmt::format("{} is in a request or a trade", (busy(me->key) ? *me : *target).name));
    if (mine.in_combat || theirs.in_combat)
        return refuse(*me, target_guid, TradeRequestResponse::Busy, fmt::format("{} is in combat", (mine.in_combat ? *me : *target).name));
    if (const auto* bad = first_corrupted(sink_, *me, *target))
        return refuse(*me, target_guid, TradeRequestResponse::RejectCorrupted, fmt::format("{} is Corrupted", bad->name));
    if (const auto apart = out_of_reach(*me, mine, *target, theirs)) return refuse(*me, target_guid, TradeRequestResponse::RejectDistance, *apart);
    // Probation (docs/accounts.md "Probation") last, so that every other refusal keeps its value: REJECT (5), and the requester's callout of probation_refusal.
    if (const auto probation = probation_refusal(sink_, *me, *target)) {
        refuse(*me, target_guid, probation->response, probation->why);
        for (const auto& callout : probation->callouts)
            if (callout.key == me->key) sink_.send_callout(callout.key, callout.text);   // the one who asked; the other never knew of the request
        return;
    }

    // Otherwise (captured): a 251 naming the requester goes to the target (R1Au pkt268) and in the same packet the target's own flag goes to 1, 9 of 9; its
    // partner flag goes to every view with it. The requester is sent no RPC, 6 of 6 (docs/player-trade.md:2609-2613).
    requests_.push_back(Request{*me, *target, sink_.now() + kRequestTimeout});
    sink_.send_controller_rpc(target->key, Rpc::kClientRequestTrade, Rpc::client_request_trade(me->guid));
    sink_.set_trade_flag(target->key, true);
    spdlog::info("[PlayerTrade] {} ({}) asks {} ({}) to trade; unanswered, the request ends in {} s", me->name, guid_text(me->guid), target->name,
                 guid_text(target->guid), kRequestTimeout.count());
}

void TradeService::refuse(const Player& requester, const Guid& named, TradeRequestResponse response, const std::string& why) {
    sink_.send_controller_rpc(requester.key, Rpc::kClientProcessTradeRequestResponse, Rpc::client_process_trade_request_response(named, response));
    spdlog::info("[PlayerTrade] {} asks {} to trade: refused with {} ({}): {}", requester.name, guid_text(named), name_of(response), static_cast<int>(response), why);
}

// ---- The answer (813) ----

void TradeService::answer(const std::string& client_key, const Guid& requester_guid, TradeRequestResponse response) {
    const auto me = seated(client_key, Rpc::kServerRequestTradeResponse);
    if (!me) return;
    // An 813 counts only from the target of a pending request and naming its requester; a late or stale one is ignored with a Suspect line
    // (docs/player-trade.md:2666-2667, :2675-2676).
    const auto found = std::find_if(requests_.begin(), requests_.end(), [&](const Request& pending) { return pending.target.key == client_key; });
    if (found == requests_.end()) {
        suspect(client_key, fmt::format("813 {} for {} while no request waits for an answer from this connection", name_of(response), guid_text(requester_guid)));
        return;
    }
    if (is_zero(requester_guid) || requester_guid != found->requester.guid) {
        suspect(client_key, fmt::format("813 {} names {} but the request that waits for this connection is from {}", name_of(response), guid_text(requester_guid),
                                        guid_text(found->requester.guid)));
        return;
    }
    const Request pending = *found;
    requests_.erase(found);

    // The checks at the answer (decided 2026-10-24, docs/player-trade.md:2677-2698): every 813 that matches a pending request is checked, whatever its value, as retail's
    // copy of the 813 does. A failure is a 211 with its value naming the requester to the target, as in retail's copy, and one naming the target to the requester (a
    // choice: the copy shows no 211 to the requester on a failure). The request ends as a DECLINE ends it: the target's own flag and its partner flag go to 0, and no 126
    // goes out. So a DECLINE from a player who is now too far is answered with a 6 as well.
    if (const auto refusal = answer_refusal(sink_, pending.requester, pending.target)) {
        sink_.send_controller_rpc(pending.target.key, Rpc::kClientProcessTradeRequestResponse,
                                  Rpc::client_process_trade_request_response(pending.requester.guid, refusal->response));
        sink_.send_controller_rpc(pending.requester.key, Rpc::kClientProcessTradeRequestResponse,
                                  Rpc::client_process_trade_request_response(pending.target.guid, refusal->response));
        sink_.set_trade_flag(pending.target.key, false);
        for (const auto& callout : refusal->callouts) sink_.send_callout(callout.key, callout.text);
        spdlog::info("[PlayerTrade] {} answers the request of {} with {} ({}): refused with {} ({}): {}", me->name, pending.requester.name, name_of(response),
                     static_cast<int>(response), name_of(refusal->response), static_cast<int>(refusal->response), refusal->why);
        return;
    }
    if (response == TradeRequestResponse::Accept) return open(pending);

    // DECLINE (captured): a 211 DECLINE naming the target goes to the requester, then the target's own flag and its partner flag go to 0; no 126 and no 139
    // (CANCEL pkt223 and pkt230, REJECT pkt422 and pkt425). Any other value is the same with that value (derived shape, choice) (docs/player-trade.md:2668-2672).
    sink_.send_controller_rpc(pending.requester.key, Rpc::kClientProcessTradeRequestResponse, Rpc::client_process_trade_request_response(me->guid, response));
    sink_.set_trade_flag(pending.target.key, false);
    spdlog::info("[PlayerTrade] {} answers the request of {} with {} ({})", me->name, pending.requester.name, name_of(response), static_cast<int>(response));
}

void TradeService::open(const Request& accepted) {
    Trade trade;
    trade.guid = sink_.new_guid();
    trade.members[0].player = accepted.requester;
    trade.members[1].player = accepted.target;
    const Guid guid = trade.guid;
    trades_.push_back(std::move(trade));

    // ACCEPT (captured): a 126 goes to each player, naming the other (S1Au pkt363 at the requester, R1Au pkt391 at the target), one trade guid in both; the
    // requester's own flag goes to 1 in the packet of its 126, 5 of 5, with its partner flag to every view. The target's flag has been 1 since the 251, so it is
    // not set again (docs/player-trade.md:2660-2667).
    sink_.send_controller_rpc(accepted.requester.key, Rpc::kClientBeginTrade, Rpc::client_begin_trade(guid, accepted.target.guid));
    sink_.send_controller_rpc(accepted.target.key, Rpc::kClientBeginTrade, Rpc::client_begin_trade(guid, accepted.requester.guid));
    sink_.set_trade_flag(accepted.requester.key, true);
    spdlog::info("[PlayerTrade] {} accepts the request of {}: trade {} is open", accepted.target.name, accepted.requester.name, guid_text(guid));
}

// ---- The window: an offer (1010) ----

void TradeService::offer(const std::string& client_key, const Guid& trade_guid, const TradeItems& items) {
    const auto me = seated(client_key, Rpc::kServerUpdateTradeItems);
    if (!me) return;
    const auto found = trade_named(client_key, trade_guid, nullptr, Rpc::kServerUpdateTradeItems);
    if (found == trades_.end()) return;
    Trade& trade = *found;
    if (trade.completing) {
        // Until P2 the trade still stands and takes no more 1010 or 1011 (docs/player-trade.md:2992-2993).
        spdlog::info("[PlayerTrade] 1010 from {} ignored: trade {} is settled and waits for its last phase", me->name, guid_text(trade.guid));
        return;
    }
    const size_t mine = trade.index_of(client_key);
    trade.members[mine].player = *me;
    Member& self = trade.members[mine];
    Member& other = trade.members[1 - mine];

    // Retail's copy of the 1010 makes its tests in this order, and a failed test drops the call and sends the sender nothing: the trade guid (trade_named), the own state,
    // the Version, the offer (docs/player-trade.md:1374-1393). This function makes them in that order. That a settled trade is dropped right after the guid is this
    // server's own choice, and nothing shows it: a settled trade has both sides CONFIRMED, which the test of the state drops as well, with another log line.
    // A 1010 from a side that is LOCKED or CONFIRMED is dropped with a log line and no Suspect line (decided 2026-10-24, :2726-2736). A stock client sets its own
    // state when the 178 arrives, so an honest one can have a 1010 in flight behind its own LOCK.
    if (self.state != State::Opened) {
        spdlog::info("[PlayerTrade] 1010 from {} dropped in trade {}: its side is {}, not OPENED", self.player.name, guid_text(trade.guid), state_name(self.state));
        return;
    }
    // A 1010 whose Version is not above the Version of that side's last accepted 1010 is dropped with a Suspect line (decided 2026-10-24, :2737-2747). The compare is
    // signed, as retail's (:1384-1390). A side with no accepted 1010 is at Version 0 (Member::offer), so its first, Version 1 in all the captures, passes (choice). A
    // refused 1010 (check_offer, below) stores no Version, so the next one may carry the Version of the refused one.
    if (items.version <= self.offer.version) {
        suspect(client_key, fmt::format("1010 of trade {} has Version {}, not above the Version {} of this side's last accepted 1010: dropped", guid_text(trade.guid),
                                        items.version, self.offer.version));
        return;
    }

    // Every 1010 runs the checks of the settle against the sender now (docs/player-trade.md:2716-2725), an unchanged re-send too. An invalid one changes nothing:
    // the sender is sent a 313 with its last valid offer and the Version of the 1010 it answers, the partner is sent nothing, and a Suspect line is written (:2748-2756).
    if (const auto reason = sink_.check_offer(side_of(self.player, items))) {
        TradeItems last = self.offer;
        last.version = items.version;
        sink_.send_controller_rpc(self.player.key, Rpc::kClientUpdateTrade, Rpc::client_update_trade(self.player.guid, last));
        suspect(client_key, fmt::format("1010 of trade {} (Version {}, {} item(s), {} copper) is not what this player holds: {}; its last valid offer is sent back",
                                        guid_text(trade.guid), items.version, items.items.size(), items.copper, to_string(*reason)));
        return;
    }

    // A valid 1010 (captured): a 313 naming the sender goes to the sender, bit-identical from bit 129 on with the Version, 49 of 49, and one naming the sender goes to
    // the partner (derived: the 313 is the only RPC that carries an offer to a client). Both go out at once (docs/player-trade.md:2710-2715).
    const bool changed = !same_offer(self.offer, items);
    self.offer = items;
    self.offered_at = sink_.now();
    const auto shown = Rpc::client_update_trade(self.player.guid, items);
    sink_.send_controller_rpc(self.player.key, Rpc::kClientUpdateTrade, shown);
    sink_.send_controller_rpc(other.player.key, Rpc::kClientUpdateTrade, shown);
    spdlog::info("[PlayerTrade] {} offers {} item(s) and {} copper in trade {} (Version {}{})", self.player.name, items.items.size(), items.copper,
                 guid_text(trade.guid), items.version, changed ? "" : ", unchanged");

    // Every accepted 1010 reopens a partner that is LOCKED, after the two 313, with a 296 naming it sent to both players, whether the offer changed or not (decided
    // 2026-10-24, docs/player-trade.md:2757-2770): retail's copy of the 1010 has no test of a change and reopens a partner it holds as LOCKED on every call it accepts
    // (:1402-1406, :1411-1412). Without it a repeat of the sender's offer left the partner locked in the service while a stock client's window showed it open (the stuck
    // lock, :2771-2781). A CONFIRMED partner is left alone, as retail's copy leaves it, and is not met: it is confirmed only while the sender is locked or confirmed too,
    // and such a sender's 1010 was dropped above. The sender is OPENED here, so it is not reopened.
    if (other.state == State::Locked) reopen(trade, 1 - mine);
}

// ---- The window: a step (1011) ----

void TradeService::transaction(const std::string& client_key, const Guid& partner, const Guid& trade_guid, TradeTransactionRequest step) {
    const auto me = seated(client_key, Rpc::kServerUpdateTradeTransaction);
    if (!me) return;
    // A CANCEL_TRADE that names the zero guid as the partner is what a stock client sends from the X and Escape of its window: CloseTradeWindow zeroes the trade data, the
    // partner included, before it sends, and the trade guid it carries is the trade's (docs/player-trade.md:1475-1489). It ends the trade, so its partner is not tested
    // (decided 2026-10-24, :2908-2916; it gets no Suspect line, :3495-3502). A CANCEL that names another player than the partner, and every other step that names the
    // zero guid, are refused as before.
    const bool closes_the_window = step == TradeTransactionRequest::CancelTrade && is_zero(partner);
    const auto found = trade_named(client_key, trade_guid, closes_the_window ? nullptr : &partner, Rpc::kServerUpdateTradeTransaction);
    if (found == trades_.end()) return;
    Trade& trade = *found;
    if (trade.completing) {
        spdlog::info("[PlayerTrade] 1011 from {} ignored: trade {} is settled and waits for its last phase", me->name, guid_text(trade.guid));
        return;
    }
    const size_t mine = trade.index_of(client_key);
    trade.members[mine].player = *me;
    switch (step) {
        case TradeTransactionRequest::OpenTrade:
            // A 1011 with OPEN_TRADE from a member is ignored and logged: nothing shows what it would do (docs/player-trade.md:2707-2709).
            spdlog::info("[PlayerTrade] 1011 OPEN_TRADE from {} ignored in trade {}", me->name, guid_text(trade.guid));
            return;
        case TradeTransactionRequest::CancelTrade:
            // CANCEL_TRADE is derived, never captured: the ending of a trade, for both players. The one who cancelled is sent a 139 FAILURE like the other one, before any
            // flag (decided 2026-10-24, docs/player-trade.md:2897-2907, :3448-3453): a stock client closes its window on a 139, and its Reject button does not close it,
            // so without a 139 of its own the player who pressed Reject would keep an open window on a trade that is gone (:1468-1474, :1500-1504).
            return end_trade(found, {true, true}, fmt::format("{} cancelled it", me->name));
        case TradeTransactionRequest::LockTrade: return lock(trade, mine);
        case TradeTransactionRequest::UnlockTrade: return unlock(trade, mine);
        case TradeTransactionRequest::FinalizeTrade: return finalize(found, mine);
    }
}

void TradeService::lock(Trade& trade, size_t mine) {
    Member& self = trade.members[mine];
    const Member& other = trade.members[1 - mine];
    const Clock::time_point now = sink_.now();
    // Retail's LOCK makes its tests in one order, and the first that fails ends it: no stamp, no 178, no change of state (docs/player-trade.md:1520-1546, :2782-2803).
    // 1. The cooldown: refused with the callout if less than kLockCooldown has passed since the stamp of the side -- its last accepted LOCK or FINALIZE -- or since
    // the server last handled a valid 1010 of the partner, the opening ones and unchanged re-sends included (:2811-2833, section 8, :703-757). A side with no stamp
    // and a partner that has made no valid 1010 yet start no cooldown.
    const bool stamped = within_cooldown(self.stamped_at, now);
    if (stamped || within_cooldown(other.offered_at, now)) {
        sink_.send_callout(self.player.key, std::string(kCooldownCalloutText));
        const std::string since = stamped ? std::string("its side was locked or confirmed") : fmt::format("{} offered", other.player.name);
        spdlog::info("[PlayerTrade] LOCK from {} refused in trade {}: {} less than {} ms ago", self.player.name, guid_text(trade.guid), since, kLockCooldown.count());
        return;
    }
    // 2. The state: a LOCK from a side that is already locked or confirmed is ignored and logged (docs/player-trade.md:2794-2795). The state of the partner is not
    // looked at (:2803).
    if (self.state != State::Opened) {
        spdlog::info("[PlayerTrade] LOCK from {} ignored in trade {}: its side is already locked", self.player.name, guid_text(trade.guid));
        return;
    }
    // 3. to 5. The items of the offer, the cap on the purse and the room for what the locker would receive (TradeSettlement::check_lock; :2796-2801). The items are
    // refused with a log line and no text; the cap and the room with a callout to the locker alone.
    if (const auto reason = sink_.check_lock(side_of(self.player, self.offer), side_of(other.player, other.offer))) {
        if (*reason == Reason::WalletCap) sink_.send_callout(self.player.key, std::string(kMaxCurrencyCalloutText));
        if (*reason == Reason::NoRoom) sink_.send_callout(self.player.key, std::string(kLockNoRoomCalloutText));
        if (*reason == Reason::CorruptedDropReturnBlocked)
            sink_.send_callout(self.player.key, "You cannot reclaim an item dropped while Corrupted.");
        spdlog::info("[PlayerTrade] LOCK from {} refused in trade {}: {}", self.player.name, guid_text(trade.guid), to_string(*reason));
        return;
    }
    // Otherwise the stamp is written, the sender is locked and a 178 naming it goes to both players (captured, S1Au pkt702 and pkt844) (docs/player-trade.md:2782-2783).
    self.stamped_at = now;
    self.state = State::Locked;
    tell_both(trade, Rpc::kClientLockTrade, Rpc::client_lock_trade(self.player.guid));
    spdlog::info("[PlayerTrade] {} locks its side of trade {}", self.player.name, guid_text(trade.guid));
}

void TradeService::unlock(Trade& trade, size_t mine) {
    // UNLOCK is derived, never captured. From a side that is not locked it is ignored and logged; a side that has confirmed is locked, and unlocks too
    // (docs/player-trade.md:2860-2868).
    if (trade.members[mine].state == State::Opened) {
        spdlog::info("[PlayerTrade] UNLOCK from {} ignored in trade {}: its side is not locked", trade.members[mine].player.name, guid_text(trade.guid));
        return;
    }
    reopen(trade, mine);
    // A partner that had confirmed goes back to OPENED too, with a 296 naming it, because its confirm stood on both locks and a 296 is the only RPC that moves a
    // client's side back; a partner that is only locked stays locked (docs/player-trade.md:2861-2865).
    if (trade.members[1 - mine].state == State::Confirmed) reopen(trade, 1 - mine);
}

void TradeService::reopen(Trade& trade, size_t index) {
    trade.members[index].state = State::Opened;
    tell_both(trade, Rpc::kClientUnlockTrade, Rpc::client_unlock_trade(trade.members[index].player.guid));
    spdlog::info("[PlayerTrade] {} is back to OPENED in trade {}", trade.members[index].player.name, guid_text(trade.guid));
}

void TradeService::finalize(std::list<Trade>::iterator found, size_t mine) {
    Trade& trade = *found;
    Member& self = trade.members[mine];
    Member& other = trade.members[1 - mine];
    const Clock::time_point now = sink_.now();
    // Retail's FINALIZE makes its tests in one order too, and the first that fails ends it: no stamp, no 294, no change of state, and the trade stays open
    // (docs/player-trade.md:1547-1569, :2869-2896).
    // 1. The cooldown, of the stamp of the side only: the partner's offers do not count for a FINALIZE (:2817-2818).
    if (within_cooldown(self.stamped_at, now)) {
        sink_.send_callout(self.player.key, std::string(kCooldownCalloutText));
        spdlog::info("[PlayerTrade] FINALIZE from {} refused in trade {}: its side was locked or confirmed less than {} ms ago", self.player.name, guid_text(trade.guid),
                     kLockCooldown.count());
        return;
    }
    // 2. The states: accepted only when both sides are locked and the sender has not confirmed, otherwise ignored and logged (:2869-2871, :2883).
    if (self.state != State::Locked || other.state == State::Opened) {
        spdlog::info("[PlayerTrade] FINALIZE from {} ignored in trade {}: its side is {} and the partner's is {}", self.player.name, guid_text(trade.guid),
                     state_name(self.state), state_name(other.state));
        return;
    }
    // 3. and 4. The items of the offer and the room for what the sender would receive (TradeSettlement::check_finalize; :2884-2887). The items are refused with a log
    // line and no text, the room with a callout to the sender alone. The cap is not checked again (:2976-2977).
    if (const auto reason = sink_.check_finalize(side_of(self.player, self.offer), side_of(other.player, other.offer))) {
        if (*reason == Reason::NoRoom) sink_.send_callout(self.player.key, std::string(kFinalizeNoRoomCalloutText));
        if (*reason == Reason::CorruptedDropReturnBlocked)
            sink_.send_callout(self.player.key, "You cannot reclaim an item dropped while Corrupted.");
        spdlog::info("[PlayerTrade] FINALIZE from {} refused in trade {}: {}", self.player.name, guid_text(trade.guid), to_string(*reason));
        return;
    }
    // A 294 naming the sender goes to the sender on every FINALIZE, and to the other player only while that player has not confirmed: the second confirmer's 294
    // never reached the first confirmer, the completion packets standing in for it (docs/player-trade.md:837-842, :2871-2872). The stamp of the side is written.
    const bool partner_confirmed = other.state == State::Confirmed;
    self.stamped_at = now;
    self.state = State::Confirmed;
    const auto confirmed = Rpc::client_trade_confirmed(self.player.guid);
    sink_.send_controller_rpc(self.player.key, Rpc::kClientTradeConfirmed, confirmed);
    if (!partner_confirmed) sink_.send_controller_rpc(other.player.key, Rpc::kClientTradeConfirmed, confirmed);
    spdlog::info("[PlayerTrade] {} confirms trade {}", self.player.name, guid_text(trade.guid));
    // When both have confirmed, the trade is settled.
    if (partner_confirmed) complete(found);
}

// ---- The settle and the completion ----

void TradeService::complete(std::list<Trade>::iterator found) {
    Trade& trade = *found;
    // Both offers are checked again and the swap is stored by the sink, in one call; the sides are in the order requester, target (docs/player-trade.md:2926-2936).
    const Outcome outcome = sink_.settle(side_of(trade.members[0].player, trade.members[0].offer), side_of(trade.members[1].player, trade.members[1].offer));
    if (const auto* stored = std::get_if<Done>(&outcome)) {
        // P1 goes to both players at once and P2 kCompletionGap later from the tick. Until P2 the trade still stands (docs/player-trade.md:2989-2993).
        trade.done = stored->sides;
        trade.completing = true;
        trade.pays_at = sink_.now() + kCompletionGap;
        spdlog::info("[PlayerTrade] trade {} between {} and {} is settled: P1 now, P2 in {} ms", guid_text(trade.guid), trade.members[0].player.name,
                     trade.members[1].player.name, kCompletionGap.count());
        for (size_t i = 0; i < trade.members.size(); ++i) {
            const std::string& key = trade.members[i].player.key;
            sink_.send_given(key, trade.done[i]);
            // The wallet block goes in P1 only for a net debit (docs/player-trade.md:3067-3077). Compared unsigned: wire copper is a u64.
            if (trade.done[i].copper_given > trade.done[i].copper_got) sink_.send_wallet(key);
        }
        return;
    }
    // A refusal or a failed store: a 139 FAILURE to both players, both flags to 0, nothing changed (docs/player-trade.md:2986-2988).
    std::string why;
    if (const auto* refused = std::get_if<Refused>(&outcome)) {
        if (refused->reason == Reason::CorruptedDropReturnBlocked)
            for (const Member& member : trade.members)
                sink_.send_callout(member.player.key, "You cannot reclaim an item dropped while Corrupted.");
        why = fmt::format("the swap was refused for {}: {}", refused->side < trade.members.size() ? trade.members[refused->side].player.name : std::string("?"),
                          to_string(refused->reason));
    } else {
        why = fmt::format("the swap was not stored ({})", name_of(std::get<NotStored>(outcome).answer));
    }
    end_trade(found, {true, true}, why);
}

void TradeService::pay(const Trade& trade) {
    // P2 (captured): the 266 and the 236 Adds (the sink), the 139 SUCCESS, then the own flag and the partner flag to 0, then the wallet block, and the wallet only for
    // a net credit. The flag goes before the wallet (docs/player-trade.md:3005-3017, :3067-3077, :3208-3224; the order inside a packet, :917-922). Sent to whoever is still
    // connected (:3112-3125).
    // Three passes. One set_trade_flag sends the player's own flag AND its partner flag to every view of that player (trade_service.h:84-86), and in all 12 captures the
    // partner flag is in the 139's packet or 3 to 36 ms after it (:933-937). So both players are sent the 266, the 236 and the 139 before any flag goes: finishing
    // the requester first would send the target the requester's partner flag before the target's own 139.
    // The third pass is the story check of what each side received (recount_story_items, with the side's own SideDone). No capture has a quest-counted item, so where it
    // goes is a choice: after everything the captures order, so that a quest update falls between no 236 and 139 and no 139 and flag, and once a player. P1 has none.
    for (size_t i = 0; i < trade.members.size(); ++i) {
        const Member& member = trade.members[i];
        if (member.gone) continue;
        sink_.send_received(member.player.key, trade.done[i]);
        sink_.send_controller_rpc(member.player.key, Rpc::kClientCloseTrade, Rpc::client_close_trade(TradeStatus::Success));
    }
    for (size_t i = 0; i < trade.members.size(); ++i) {
        const Member& member = trade.members[i];
        if (member.gone) continue;
        sink_.set_trade_flag(member.player.key, false);
        if (trade.done[i].copper_got > trade.done[i].copper_given) sink_.send_wallet(member.player.key);
    }
    for (size_t i = 0; i < trade.members.size(); ++i) {
        const Member& member = trade.members[i];
        if (member.gone) continue;
        sink_.recount_story_items(member.player.key, trade.done[i]);
    }
    spdlog::info("[PlayerTrade] trade {} between {} and {} is complete", guid_text(trade.guid), trade.members[0].player.name, trade.members[1].player.name);
}

void TradeService::end_trade(std::list<Trade>::iterator found, std::array<bool, 2> tell, const std::string& why) {
    // The trade leaves the registry before the sink is called. Each side named in `tell` is sent a 139 FAILURE (derived: a single 0 bit), then both flags go to 0
    // (docs/player-trade.md:3444-3454). No ending is captured (:3437); the order is the one of P2: every 139 before any flag, because one set_trade_flag also sends
    // the player's partner flag to the other player's view (trade_service.h:84-86) and no capture has a partner flag before the 139 (:933-937).
    const Trade trade = std::move(*found);
    trades_.erase(found);
    for (size_t i = 0; i < trade.members.size(); ++i) {
        if (tell[i]) sink_.send_controller_rpc(trade.members[i].player.key, Rpc::kClientCloseTrade, Rpc::client_close_trade(TradeStatus::Failure));
    }
    for (const Member& member : trade.members) sink_.set_trade_flag(member.player.key, false);
    spdlog::info("[PlayerTrade] trade {} between {} and {} ends in failure: {}", guid_text(trade.guid), trade.members[0].player.name, trade.members[1].player.name, why);
}

// ---- The clock and the endings ----

void TradeService::tick(Clock::time_point now) {
    // 65 s without an answer: a 211 TIMEOUT to the requester, and the target's flags go to 0 (docs/player-trade.md:2673-2674, :3710-3718). Taken out of the registry first.
    std::vector<Request> expired;
    for (auto it = requests_.begin(); it != requests_.end();) {
        if (it->expires > now) {
            ++it;
            continue;
        }
        expired.push_back(*it);
        it = requests_.erase(it);
    }
    for (const Request& ended : expired) {
        sink_.send_controller_rpc(ended.requester.key, Rpc::kClientProcessTradeRequestResponse,
                                  Rpc::client_process_trade_request_response(ended.target.guid, TradeRequestResponse::Timeout));
        sink_.set_trade_flag(ended.target.key, false);
        spdlog::info("[PlayerTrade] the request of {} to {} timed out", ended.requester.name, ended.target.name);
    }
    // P2 of a settled trade, when it is due (docs/player-trade.md:2989-2991). Taken out of the registry first.
    std::vector<Trade> due;
    for (auto it = trades_.begin(); it != trades_.end();) {
        if (!it->completing || it->pays_at > now) {
            ++it;
            continue;
        }
        due.push_back(std::move(*it));
        it = trades_.erase(it);
    }
    for (const Trade& trade : due) pay(trade);
}

void TradeService::forget(const std::string& client_key) {
    deaths_.erase(client_key);
    leave(client_key, Leaving::Disconnected);
}

void TradeService::died(const std::string& client_key, Clock::time_point died_at) {
    // Once a death, by its time (Character::died_at): settle_player_death asks on every keepalive while the player lies dead, so the same death comes here again and
    // again. What the player is in when the death is first told ends. A request or an answer is refused while either player is dead (docs/player-trade.md:2616-2656,
    // :2677-2698), so none is opened under the death; a trade whose swap is stored is the one thing a repeat finds to log, and only a later death, which has another
    // time, ends what the player is in then. The wear of a death is settled the same way (src/net/durability_service.cpp:226-227); the memory is dropped with the
    // connection, in `forget`.
    // The check only looks the key up and inserts nothing: the first death of a connection is acted on whatever its time, `Clock::time_point{}` included.
    if (const auto known = deaths_.find(client_key); known != deaths_.end() && known->second == died_at) return;
    deaths_.insert_or_assign(client_key, died_at);
    leave(client_key, Leaving::Died);
}

void TradeService::teleported(const std::string& client_key) { leave(client_key, Leaving::Teleported); }

void TradeService::leave(const std::string& client_key, Leaving how) {
    const char* const what = how == Leaving::Disconnected ? "disconnected" : how == Leaving::Died ? "died" : "was teleported";
    // During an unanswered request the ending is silent and only the target's flag goes to 0: no RPC withdraws a request, and a 139 would reach a client with no
    // window (docs/player-trade.md:3455-3457).
    for (auto it = requests_.begin(); it != requests_.end();) {
        if (!it->has(client_key)) {
            ++it;
            continue;
        }
        const Request ended = *it;
        it = requests_.erase(it);
        sink_.set_trade_flag(ended.target.key, false);
        spdlog::info("[PlayerTrade] the request of {} to {} ends without a word: {} {}", ended.requester.name, ended.target.name,
                     client_key == ended.requester.key ? ended.requester.name : ended.target.name, what);
    }
    for (auto it = trades_.begin(); it != trades_.end();) {
        const size_t mine = it->index_of(client_key);
        if (mine == Trade::kNobody) {
            ++it;
            continue;
        }
        if (it->completing) {
            // An ending after the store leaves the swap standing, and P2 is still sent to whoever is connected (docs/player-trade.md:3112-3125). A side whose
            // connection went away is skipped by P2; when both are gone nobody is left to send it to.
            if (how == Leaving::Disconnected) {
                it->members[mine].gone = true;
                sink_.set_trade_flag(client_key, false);
            }
            spdlog::info("[PlayerTrade] {} {} after the swap of trade {} was stored: the swap stands", it->members[mine].player.name, what, guid_text(it->guid));
            it = it->members[0].gone && it->members[1].gone ? trades_.erase(it) : std::next(it);
            continue;
        }
        // In a trade the other player is sent a 139 FAILURE and both flags go to 0; a member who is still connected but died or was teleported is sent the FAILURE
        // too (docs/player-trade.md:3448-3454).
        const bool told = how != Leaving::Disconnected;
        const std::array<bool, 2> tell{told || mine != 0, told || mine != 1};
        const auto next = std::next(it);
        end_trade(it, tell, fmt::format("{} {}", it->members[mine].player.name, what));
        it = next;
    }
}

}  // namespace aoc::player_trade
