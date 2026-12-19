#pragma once
// `!market`: the settlement marketplace driven by hand, so a test can list, buy and set the mayor's tax with one GM and the logged-in test bot (net/test_player.h)
// and see the tax a purchase is charged. This file is the words and the requests only. It reads a line (every refusal of the grammar is a text here) and builds the
// C>S parameter blocks the client's window would send -- 802 registration, 801 purchase, 918 tax override -- with the writers the codec keeps for tests and probes
// (features/marketplace/wire/marketplace_codec.h, features/nodes/wire/node_tax_codec.h). Which connection and which held stack a line means is GameServer's; every
// request reaches the Marketplace through the methods the RPC dispatch calls, so the command cannot do what a client could not.
// Shaped like features/player_trade/dev/player_trade_command.h.
#include "features/marketplace/wire/marketplace_codec.h"
#include "features/nodes/wire/node_tax_codec.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::marketplace_dev {

/// The arguments `!help` shows for the command, and what a refused line ends with.
inline constexpr std::string_view kMarketUsage{
    "open | list <0xrecord> <quantity> <copper each> | buy <listing id> [quantity] | tax <percent 0-100> | response <179|180|181|182> <code 1-19>"};

/// The tag of the row `tax_wire` sets.
inline constexpr std::string_view kMarketplaceTaxTag{"NodeTax.GoodsTax.MarketplaceTax"};

/// One `!market` line, understood.
struct MarketCommand {
    enum class Verb : uint8_t { Open, List, Buy, Tax, Response };
    Verb verb = Verb::Open;
    uint64_t record = 0;       ///< List: the item record, typed as 0x<hex>.
    uint32_t quantity = 0;     ///< List: how many of the stack, at least 1. Buy: how many of the listing, at least 1 (1 when not typed).
    uint64_t copper = 0;       ///< List: the price of one unit in copper, at least 1.
    std::string listing;       ///< Buy: the listing id, 32 hex digits.
    uint32_t percent = 0;      ///< Tax: the Marketplace tax rate the mayor sets, 0 to 100.
    uint32_t field = 0;        ///< Response: the field the next write is answered on, 179 / 180 / 181 / 182 (Marketplace::force_response).
    uint32_t code = 0;         ///< Response: the EMarketplaceResponse code to answer with, 1 to 19 (marketplace_codec.h:62-83; 0 is SUCCESS and cannot be forced).
    bool operator==(const MarketCommand&) const = default;
};

struct ParsedMarketCommand {
    std::optional<MarketCommand> command;   ///< nullopt when the line is refused.
    std::string refusal;                    ///< The reply that says why and what to type instead; empty when `command` is set.
};

/// Reads the words that come after `!market`: `<verb> [arguments]`, the verb in any case. A whole number is digits and nothing else. Never throws.
ParsedMarketCommand parse_market_command(const std::vector<std::string>& words);

/// 802 as the window writes it: the held stack `instance_id` of `record` (at `quality`, created at `creation_time`) listed as `quantity` of it, at `copper` each. The
/// item's own quantity is the listed one: a partial-stack listing mints a new id and the service checks the quantity (net/marketplace.cpp). The market is {}, which
/// the service resolves to the market the character opened last.
aoc::protocol::emit::MarketplaceRegistrationWire registration_wire(const std::string& instance_id, uint64_t record, uint32_t quality,
                                                                   uint64_t creation_time, uint32_t quantity, uint64_t copper);
aoc::protocol::emit::BunchWriter registration_request(const aoc::protocol::emit::MarketplaceRegistrationWire& wire);

/// 801: `quantity` of the listing `listing` (32 hex digits), in the market the character opened last. Nothing when the id is not 32 hex digits.
std::optional<aoc::protocol::emit::MarketplacePurchaseWire> purchase_wire(const std::string& listing, int32_t quantity);
aoc::protocol::emit::BunchWriter purchase_request(const aoc::protocol::emit::MarketplacePurchaseWire& wire);

/// The 918 body: `rows` is the node's table (NodeTaxes::rows(node)); its MarketplaceTax row gets `percent / 100` and use_override, and only that row is sent. Nothing
/// when `rows` has no MarketplaceTax row.
std::optional<aoc::protocol::emit::NodeTaxDetails> tax_wire(int64_t node, const std::vector<aoc::protocol::emit::NodeTaxEntry>& rows, uint32_t percent);
aoc::protocol::emit::BunchWriter tax_request(const aoc::protocol::emit::NodeTaxDetails& wire);

}  // namespace aoc::marketplace_dev
