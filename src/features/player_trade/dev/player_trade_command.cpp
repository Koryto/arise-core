#include "features/player_trade/dev/player_trade_command.h"

#include "features/player_trade/data/trade_rules.h"
#include "items/inventory.h"
#include "protocol/emit/group_update_codec.h"
#include "stats/stat_sheet.h"   // ci_equals, header-only

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <fmt/format.h>
#include <limits>
#include <system_error>
#include <utility>

namespace aoc::player_trade {

namespace {

using aoc::protocol::emit::guid_text;
using aoc::stats::ci_equals;
using Verb = PlayerTradeCommand::Verb;
using View = TradeService::View;

/// The verbs, as typed, and the line a wrong use of each is answered with (after "!playertrade [bot] ").
struct VerbEntry {
    std::string_view word;
    Verb verb;
    std::string_view usage;
};
constexpr std::array<VerbEntry, 10> kVerbs{{
    {"info", Verb::Info, "info"},
    {"request", Verb::Request, "request <name>"},
    {"accept", Verb::Accept, "accept"},
    {"decline", Verb::Decline, "decline"},
    {"offer", Verb::Offer, "offer [bag <0-2>] <slot> [qty]"},
    {"money", Verb::Money, "money <copper>"},
    {"lock", Verb::Lock, "lock"},
    {"unlock", Verb::Unlock, "unlock"},
    {"confirm", Verb::Confirm, "confirm"},
    {"cancel", Verb::Cancel, "cancel"},
}};

ParsedPlayerTradeCommand refused(std::string text) {
    ParsedPlayerTradeCommand parsed;
    parsed.refusal = std::move(text);
    return parsed;
}

std::string usage_line() { return "Usage: !playertrade " + std::string(kPlayerTradeUsage); }

bool is_digits(std::string_view word) {
    return !word.empty() && std::all_of(word.begin(), word.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

/// A whole decimal number in 32 bits: digits and nothing else (no sign, no space, no "0x"); nothing for one that does not fit.
std::optional<uint32_t> whole_number(const std::string& word) {
    if (!is_digits(word)) return std::nullopt;
    uint32_t value = 0;
    const auto result = std::from_chars(word.data(), word.data() + word.size(), value);
    if (result.ec != std::errc{} || result.ptr != word.data() + word.size()) return std::nullopt;
    return value;
}

/// Copper: a whole number from 0 to kMostCopper (data/trade_rules.h; the settlement refuses more, so the command says so before the offer is sent). `refusal`
/// says which of the three ways a word fails (a minus sign, not a number, too much).
std::optional<uint64_t> copper_of(const std::string& word, std::string& refusal) {
    if (word.size() > 1 && word.front() == '-' && is_digits(std::string_view(word).substr(1))) {
        refusal = fmt::format("{} copper is a negative amount: an offer takes whole copper from 0 up", word);
        return std::nullopt;
    }
    if (!is_digits(word)) {
        refusal = fmt::format("\"{}\" is not a whole number of copper (1 silver is 100 copper, 1 gold is 10000)", word);
        return std::nullopt;
    }
    uint64_t value = 0;
    const auto result = std::from_chars(word.data(), word.data() + word.size(), value);
    if (result.ec != std::errc{} || result.ptr != word.data() + word.size() || value > kMostCopper) {
        refusal = fmt::format("{} copper is more than one offer may name (at most {})", word, kMostCopper);
        return std::nullopt;
    }
    return value;
}

int32_t next_version(int32_t version) { return version < std::numeric_limits<int32_t>::max() ? version + 1 : version; }

std::string item_text(uint64_t record, const ItemNamer& item_name) {
    return item_name ? item_name(record) : fmt::format("{:#x}", record);
}

/// "Oak Wood x5, Copper x3 and 10000 copper", or "nothing". The quantity is the outer one of the wire state, the one the settlement reads (trade_settlement.h:56-58).
std::string offer_text(const TradeItems& offer, const ItemNamer& item_name) {
    std::string text;
    for (const auto& item : offer.items) {
        if (!text.empty()) text += ", ";
        text += fmt::format("{} x{}", item_text(item.instance.variant.item_id, item_name), item.quantity);
    }
    if (offer.copper) text += fmt::format("{}{} copper", text.empty() ? "" : " and ", offer.copper);
    return text.empty() ? std::string("nothing") : text;
}

}  // namespace

// ---- The line ----

ParsedPlayerTradeCommand parse_player_trade_command(const std::vector<std::string>& words) {
    PlayerTradeCommand command;
    size_t at = 0;
    if (!words.empty() && ci_equals(words[0], "bot")) {
        command.as_bot = true;
        at = 1;
    }
    if (at >= words.size()) return refused(usage_line());
    const auto entry = std::find_if(kVerbs.begin(), kVerbs.end(), [&](const VerbEntry& known) { return ci_equals(known.word, words[at]); });
    if (entry == kVerbs.end()) return refused("No verb \"" + words[at] + "\". " + usage_line());
    command.verb = entry->verb;
    const size_t first = at + 1;   // the first word after the verb
    const auto wrong_use = [&] { return refused("Usage: !playertrade [bot] " + std::string(entry->usage)); };

    switch (command.verb) {
        case Verb::Info:
        case Verb::Accept:
        case Verb::Decline:
        case Verb::Lock:
        case Verb::Unlock:
        case Verb::Confirm:
        case Verb::Cancel:
            if (first != words.size()) return wrong_use();
            break;
        case Verb::Request:
            if (first == words.size()) return wrong_use();
            for (size_t i = first; i < words.size(); ++i) command.name += (i == first ? "" : " ") + words[i];
            break;
        case Verb::Money: {
            if (first + 1 != words.size()) return wrong_use();
            std::string refusal;
            const auto copper = copper_of(words[first], refusal);
            if (!copper) return refused(std::move(refusal));
            command.copper = *copper;
            break;
        }
        case Verb::Offer: {
            size_t next = first;
            if (next < words.size() && ci_equals(words[next], "bag")) {
                if (next + 1 >= words.size()) return wrong_use();
                const auto bag = whole_number(words[next + 1]);
                if (!bag || *bag >= aoc::items::kResourceBagSlots.size())
                    return refused("A resource bag is 0, 1 or 2 (the three bag slots a character wears), not \"" + words[next + 1] + "\"");
                command.bag = *bag;
                next += 2;
            }
            if (next >= words.size()) return wrong_use();
            const auto slot = whole_number(words[next]);
            if (!slot) return refused("\"" + words[next] + "\" is not a slot number");
            command.slot = *slot;
            ++next;
            if (next < words.size()) {
                const auto quantity = whole_number(words[next]);
                if (!quantity) return refused("\"" + words[next] + "\" is not a quantity (a whole number; 0 takes the item out of the offer)");
                command.quantity = *quantity;
                ++next;
            }
            if (next != words.size()) return wrong_use();
            break;
        }
    }
    ParsedPlayerTradeCommand parsed;
    parsed.command = std::move(command);
    return parsed;
}

// ---- What the player is in ----

std::string refuse_in_state(Verb verb, const std::string& who, const std::optional<View>& view) {
    switch (verb) {
        case Verb::Info: return {};
        case Verb::Request:
            if (!view) return {};
            return fmt::format("{} is already in a request or a trade (!playertrade info says which)", who);
        case Verb::Accept:
        case Verb::Decline:
            if (view && view->kind == View::Kind::Asked) return {};
            if (!view) return fmt::format("Nobody has asked {} to trade", who);
            if (view->kind == View::Kind::Asking) return fmt::format("{} asked {} to trade: the answer is {}'s, not {}'s", who, view->other.name, view->other.name, who);
            return fmt::format("{} is in an open trade: there is no request to answer", who);
        case Verb::Offer:
        case Verb::Money:
        case Verb::Lock:
        case Verb::Unlock:
        case Verb::Confirm:
        case Verb::Cancel:
            if (!view) return fmt::format("{} is in no open trade (one asks, the other accepts: !playertrade [bot] request <name>, then accept)", who);
            if (view->kind == View::Kind::Asking)
                return fmt::format("{} has asked {} to trade and waits for the answer; a request cannot be withdrawn and ends after {} s", who, view->other.name,
                                   kRequestTimeout.count());
            if (view->kind == View::Kind::Asked) return fmt::format("{} asked {} to trade: accept or decline first", view->other.name, who);
            if (view->settled) return fmt::format("The swap of {}'s trade is stored: nothing more can be changed, the last phase follows", who);
            return {};
    }
    return {};
}

// ---- The offer ----

EditedOffer offer_with_item(const TradeItems& current, const aoc::protocol::emit::PlainItemWireState& held, std::optional<uint32_t> quantity) {
    EditedOffer edited;
    const uint32_t wanted = quantity.value_or(held.quantity);
    if (wanted > held.quantity) {
        edited.refusal = fmt::format("Only {} of it {} held, not {}", held.quantity, held.quantity == 1 ? "is" : "are", wanted);
        return edited;
    }
    TradeItems next = current;
    next.version = next_version(current.version);
    const auto at = std::find_if(next.items.begin(), next.items.end(),
                                 [&](const aoc::protocol::emit::PlainItemWireState& entry) { return entry.instance.id == held.instance.id; });
    if (wanted == 0) {
        if (at == next.items.end()) {
            edited.refusal = "That item is not in the offer";
            return edited;
        }
        next.items.erase(at);
        edited.offer = std::move(next);
        return edited;
    }
    aoc::protocol::emit::PlainItemWireState entry = held;
    entry.quantity = wanted;
    try {
        // What the service sends both players as a 313 (TradeRpcCodec::client_update_trade). It writes the offer after it has taken it, so an item it cannot write
        // must not get that far.
        (void)aoc::protocol::emit::ItemInstanceCodec::encode_plain(entry);
    } catch (const std::exception& ex) {
        edited.refusal = std::string("That item cannot be offered: ") + ex.what();
        return edited;
    }
    if (at == next.items.end()) next.items.push_back(std::move(entry));
    else *at = std::move(entry);
    edited.offer = std::move(next);
    return edited;
}

TradeItems offer_with_copper(const TradeItems& current, uint64_t copper) {
    TradeItems next = current;
    next.copper = copper;
    next.version = next_version(current.version);
    return next;
}

// ---- The state, told ----

std::vector<std::string> describe_trade(const std::string& who, const std::optional<View>& view, const ItemNamer& item_name) {
    if (!view) return {fmt::format("{} is in no request and no trade", who)};
    switch (view->kind) {
        case View::Kind::Asking:
            return {fmt::format("{} asked {} to trade and waits for the answer (the request ends after {} s)", view->self.name, view->other.name,
                                kRequestTimeout.count())};
        case View::Kind::Asked:
            return {fmt::format("{} asked {} to trade: answer with accept or decline", view->other.name, view->self.name)};
        case View::Kind::Trading: break;
    }
    std::vector<std::string> lines;
    lines.push_back(fmt::format("Trade {} of {} and {}{}", guid_text(view->trade), view->self.name, view->other.name,
                                view->settled ? ": the swap is stored, the last phase is still to come" : ""));
    lines.push_back(fmt::format("  {}: {}, offers {} (Version {})", view->self.name, TradeService::state_name(view->self_state),
                                offer_text(view->self_offer, item_name), view->self_offer.version));
    lines.push_back(fmt::format("  {}: {}, offers {} (Version {})", view->other.name, TradeService::state_name(view->other_state),
                                offer_text(view->other_offer, item_name), view->other_offer.version));
    return lines;
}

std::string brief_trade(const std::string& who, const std::optional<View>& view) {
    if (!view) return fmt::format("{} is in no request and no trade now", who);
    switch (view->kind) {
        case View::Kind::Asking: return fmt::format("{} has asked {} to trade and waits for the answer", view->self.name, view->other.name);
        case View::Kind::Asked: return fmt::format("{} is asked by {} to trade: accept or decline", view->self.name, view->other.name);
        case View::Kind::Trading: break;
    }
    return fmt::format("Trade of {} and {}: {} {}, {} {}{}", view->self.name, view->other.name, view->self.name, TradeService::state_name(view->self_state),
                       view->other.name, TradeService::state_name(view->other_state), view->settled ? " (the swap is stored)" : "");
}

std::string ignored_step_note(Verb verb, const std::optional<View>& before, const std::optional<View>& after) {
    const bool offered = verb == Verb::Offer || verb == Verb::Money;
    if (verb != Verb::Lock && verb != Verb::Unlock && verb != Verb::Confirm && !offered) return {};
    if (!before || !after || before->kind != View::Kind::Trading || after->kind != View::Kind::Trading) return {};
    if (before->self_state != after->self_state || before->other_state != after->other_state) return {};
    // An offer from a side that is LOCKED or CONFIRMED is dropped by the service with a log line and no word to anyone: TradeService::offer tests the side's state before
    // anything else about the offer (docs/player-trade.md:2726-2736). One from an OPENED side moves no state when the service takes it, so for it "no state moved" says
    // nothing, and the console's own reply tells an offer that was not taken.
    if (offered) {
        if (before->self_state == TradeService::State::Opened) return {};
        return "Nothing changed: the service drops an offer from a side that is locked or confirmed (unlock first to change it; the [PlayerTrade] line of the log says so)";
    }
    // A LOCK from an OPENED side has refusals of its own (TradeService::lock, docs/player-trade.md:2782-2803): the cooldown, after the other side's last offer and after
    // this side's own last LOCK or CONFIRM, and then, for an offer that no longer holds, the cap on the purse and the room for what the side would receive. A CONFIRM from
    // a LOCKED side whose partner is LOCKED or CONFIRMED has some too (TradeService::finalize, :2869-2896): the cooldown after this side's own last LOCK or CONFIRM, an
    // offer that no longer holds and no room. The note of each names its refusals and none says which of them it was: the [PlayerTrade] line of the log does. Every
    // other ignored step is ignored for a reason that only that line gives: a LOCK from a side that is already locked or confirmed (or still within the cooldown of its
    // own last LOCK or CONFIRM, which the service tests before the state), an UNLOCK from a side that is not locked, a CONFIRM from any other state of the two sides.
    if (verb == Verb::Lock && before->self_state == TradeService::State::Opened) {
        return fmt::format("Nothing changed: the service did not take that step (a LOCK is refused for {} ms after the other side's last offer or this side's last LOCK or "
                           "CONFIRM, when the offer no longer holds, when the copper the other side offers would take the purse past {} copper, and when what this side would "
                           "receive does not fit; the [PlayerTrade] line of the log says why)",
                           kLockCooldown.count(), kMostCopper);
    }
    if (verb == Verb::Confirm && before->self_state == TradeService::State::Locked && before->other_state != TradeService::State::Opened) {
        return fmt::format("Nothing changed: the service did not take that step (a CONFIRM is refused for {} ms after this side's last LOCK or CONFIRM, when the offer no longer "
                           "holds, and when what this side would receive does not fit; the [PlayerTrade] line of the log says why)",
                           kLockCooldown.count());
    }
    return "Nothing changed: the service did not take that step (the [PlayerTrade] line of the log says why)";
}

std::string failed_swap_note(Verb verb, const std::optional<View>& before, const std::optional<View>& after) {
    if (verb != Verb::Confirm || !before || before->kind != View::Kind::Trading || after.has_value()) return {};
    return "The swap was refused or not stored, and the trade ended in failure (the [PlayerTrade] line of the log says why)";
}

}  // namespace aoc::player_trade
