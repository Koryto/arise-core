#pragma once
// `!playertrade`: a player trade driven by hand (docs/player-trade.md:3517-3599, "The dev command"). A trade has two players, and a test with one client has the
// test bot (net/test_player.h) for the other, which has no window to press Lock in. So the command says what a window says: the verbs a client sends -- a
// request, the answer to one, an offer, a lock, an unlock, a confirm, a cancel -- as the player who typed the line or, with `bot` in front, as the logged-in bot.
// One GM and the bot run a whole trade that way, the GM's own client showing each step as retail's does (docs/self-testing.md, "A test bot with no client").
//
// This file is the words only. It reads a line (every refusal of the grammar is a text here), builds the offer a player makes next out of the last one the
// service holds, refuses a verb the player's request or trade does not allow, and tells the state of a request or a trade in lines. Which connection a name is,
// which item a slot holds and which key is the bot's are GameServer's (net/game_server/game_server_console.inl, beside `!party`); every verb reaches the trade
// through the TradeService methods the RPC dispatch calls (features/player_trade/net/trade_service.h), so the command cannot do what a client could not.
#include "features/player_trade/net/trade_service.h"
#include "protocol/emit/item_instance_codec.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::player_trade {

/// The arguments `!help` shows for the command, and what a refused line ends with.
inline constexpr std::string_view kPlayerTradeUsage{
    "[bot] info | request <name> | accept | decline | offer [bag <0-2>] <slot> [qty] | money <copper> | lock | unlock | confirm | cancel"};

/// One `!playertrade` line, understood.
struct PlayerTradeCommand {
    enum class Verb : uint8_t { Info, Request, Accept, Decline, Offer, Money, Lock, Unlock, Confirm, Cancel };
    Verb verb = Verb::Info;
    bool as_bot = false;                ///< `bot` came first: the verb is the logged-in test bot's.
    std::string name;                   ///< Request: the player asked, as typed (the words after the verb, joined by single spaces).
    /// Offer: a worn resource bag, 0 to 2 (EquipSlot ResourceBag, ResourceBag1, ResourceBag2: src/items/inventory.h:55-60); absent: the backpack. A resource
    /// never lands in the backpack (docs/chat-commands.md:85-88), so the bag is the only place a bot can offer one from.
    std::optional<uint32_t> bag;
    uint32_t slot = 0;                  ///< Offer: the slot in the backpack or in the bag.
    std::optional<uint32_t> quantity;   ///< Offer: how many of the stack; absent: the whole stack; 0: the item comes out of the offer.
    uint64_t copper = 0;                ///< Money: copper, from 0 to kMostCopper, the most one offer's Money may name (data/trade_rules.h).
    bool operator==(const PlayerTradeCommand&) const = default;
};

struct ParsedPlayerTradeCommand {
    std::optional<PlayerTradeCommand> command;   ///< nullopt when the line is refused.
    std::string refusal;                         ///< The reply that says why and what to type instead; empty when `command` is set.
};

/// Reads the words that come after `!playertrade`: `[bot] <verb> [arguments]`, `bot` and the verb in any case. A whole number is digits and nothing else. Never
/// throws.
ParsedPlayerTradeCommand parse_player_trade_command(const std::vector<std::string>& words);

/// The refusal of a verb the player's request or trade does not allow, or an empty text when it does. `who` is the player's name and `view` what
/// TradeService::view_of says of it. Info is always allowed; Request needs a player in no request and no trade; Accept and Decline need a request addressed to
/// the player; every other verb needs an open trade whose swap is not stored yet.
std::string refuse_in_state(PlayerTradeCommand::Verb verb, const std::string& who, const std::optional<TradeService::View>& view);

/// The offer a player makes next, or why it cannot: the last valid offer the service holds (TradeService::View::self_offer) with one change, and the Version one
/// more -- the 1010 carries the whole offer, so a change to one item is the offer with that item changed.
struct EditedOffer {
    std::optional<TradeItems> offer;
    std::string refusal;   ///< Empty when `offer` is set.
};
/// `current` with `held` in it as `quantity` of the stack, in place of the entry of the same instance if the offer has one. `held` is the player's instance as
/// ItemInstanceCodec::from_owned makes it, so its `quantity` is the stack held. No quantity is the whole stack, and 0 takes the item out of the offer. Refused:
/// more than the stack; an item the wire cannot carry (ItemInstanceCodec::encode_plain throws for it, and the service writes the offer to both players after it
/// has taken it); an item to take out that the offer does not hold.
EditedOffer offer_with_item(const TradeItems& current, const aoc::protocol::emit::PlainItemWireState& held, std::optional<uint32_t> quantity);
/// `current` with its copper replaced, and the Version one more. The caller checks the copper against the purse.
TradeItems offer_with_copper(const TradeItems& current, uint64_t copper);

/// The name of an item record for a line of text: its display name, or whatever the caller makes of a record with none.
using ItemNamer = std::function<std::string(uint64_t record)>;

/// What `!playertrade info` answers: the request or the trade the player is in, line by line, with the offers named by `item_name` (the record id in hex when it is
/// empty). `who` names the player when it is in neither.
std::vector<std::string> describe_trade(const std::string& who, const std::optional<TradeService::View>& view, const ItemNamer& item_name);
/// The one line that follows every other verb: who is in what state now. A refused LOCK leaves its side OPENED, and a bot is sent no callout to say so.
std::string brief_trade(const std::string& who, const std::optional<TradeService::View>& view);
/// The note that follows a Lock, Unlock or Confirm after which both sides are in the state they were in: the service ignored the step. A refused LOCK is told by
/// a callout to the player refused and an ignored step by a log line, and a bot is sent nothing, so the command says it. A LOCK from an OPENED side (State::Opened)
/// has one refusal of its own, the cooldown (kLockCooldown after the other side's last offer, TradeService::lock), and its note names it. Every other ignored step -- a
/// LOCK from a side that is already locked or confirmed, an UNLOCK from a side that is not locked, a FINALIZE out of order (TradeService::lock, ::unlock, ::finalize) --
/// is ignored for a reason only the [PlayerTrade] line of the log gives, and its note says just that. An Offer or a Money from a side that is LOCKED or CONFIRMED has one
/// too: the service drops a 1010 from such a side with a log line and nothing sent (TradeService::offer; docs/player-trade.md:2726-2736), and its note says so. An offer
/// from an OPENED side has none. Empty for every other verb, when a state changed, and when the trade is gone (a Cancel ends it).
std::string ignored_step_note(PlayerTradeCommand::Verb verb, const std::optional<TradeService::View>& before, const std::optional<TradeService::View>& after);
/// The note that follows a Confirm after which the player is in no trade: the confirm was the second one and the swap failed -- the re-check refused it or the store
/// did not take it -- so the service ended the trade in failure (TradeService::complete, which also sends both players a 139 FAILURE). `brief_trade` then reads "is in
/// no request and no trade now", the line a Cancel gets, and `ignored_step_note` is empty for a trade that is gone, so the command says it. A swap that is stored
/// leaves the trade standing as View::settled until P2, so a Confirm after which the trade is gone is that failure and nothing else. Empty for every other verb, for a
/// player who was in no trade before, and for one that still is.
std::string failed_swap_note(PlayerTradeCommand::Verb verb, const std::optional<TradeService::View>& before, const std::optional<TradeService::View>& after);

}  // namespace aoc::player_trade
