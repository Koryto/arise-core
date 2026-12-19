#include "features/marketplace/dev/marketplace_dev_command.h"

#include "items/inventory.h"
#include "protocol/emit/character_guid_codec.h"
#include "stats/stat_sheet.h"   // ci_equals, header-only

#include <algorithm>
#include <charconv>
#include <limits>
#include <system_error>
#include <utility>

namespace aoc::marketplace_dev {

using aoc::protocol::emit::BunchWriter;
using aoc::stats::ci_equals;
using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::MarketplaceCodec;
using aoc::protocol::emit::MarketplaceResponse;
using aoc::protocol::emit::MarketplacePurchaseWire;
using aoc::protocol::emit::MarketplaceRegistrationWire;
using aoc::protocol::emit::NodeTaxCodec;
using aoc::protocol::emit::NodeTaxDetails;
using aoc::protocol::emit::NodeTaxEntry;
using aoc::protocol::emit::PlainItemWireState;

namespace {

ParsedMarketCommand refused(std::string text) { return {std::nullopt, std::move(text)}; }

bool is_digits(std::string_view word) {
    return !word.empty() && std::all_of(word.begin(), word.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/// A whole decimal number: digits and nothing else; nothing for one that does not fit.
template <typename T>
std::optional<T> whole_number(const std::string& word) {
    if (!is_digits(word)) return std::nullopt;
    T value = 0;
    const auto result = std::from_chars(word.data(), word.data() + word.size(), value);
    if (result.ec != std::errc{} || result.ptr != word.data() + word.size()) return std::nullopt;
    return value;
}

/// 0x<hex digits> and nothing else, in 64 bits.
std::optional<uint64_t> hex_record(const std::string& word) {
    if (word.size() < 3 || word[0] != '0' || (word[1] != 'x' && word[1] != 'X')) return std::nullopt;
    uint64_t value = 0;
    const auto result = std::from_chars(word.data() + 2, word.data() + word.size(), value, 16);
    if (result.ec != std::errc{} || result.ptr != word.data() + word.size()) return std::nullopt;
    return value;
}

/// A quantity: a whole number from 1 that the wire's int32 holds.
std::optional<uint32_t> quantity_of(const std::string& word) {
    const auto value = whole_number<uint32_t>(word);
    if (!value || *value == 0 || *value > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) return std::nullopt;
    return value;
}

std::string usage_line() { return "Usage: !market " + std::string(kMarketUsage); }

}  // namespace

ParsedMarketCommand parse_market_command(const std::vector<std::string>& words) {
    if (words.empty()) return refused(usage_line());
    MarketCommand command;
    const auto& verb = words[0];
    if (ci_equals(verb, "open")) {
        if (words.size() != 1) return refused("Usage: !market open");
        command.verb = MarketCommand::Verb::Open;
    } else if (ci_equals(verb, "list")) {
        const std::string usage = "Usage: !market list <0xrecord> <quantity> <copper each>";
        if (words.size() != 4) return refused(usage);
        command.verb = MarketCommand::Verb::List;
        const auto record = hex_record(words[1]);
        if (!record) return refused("\"" + words[1] + "\" is not an item record (0x followed by hex digits). " + usage);
        const auto quantity = quantity_of(words[2]);
        if (!quantity) return refused("\"" + words[2] + "\" is not a quantity (a whole number from 1). " + usage);
        const auto copper = whole_number<uint64_t>(words[3]);
        if (!copper || *copper == 0) return refused("\"" + words[3] + "\" is not a price (whole copper from 1 each). " + usage);
        command.record = *record;
        command.quantity = *quantity;
        command.copper = *copper;
    } else if (ci_equals(verb, "buy")) {
        const std::string usage = "Usage: !market buy <listing id> [quantity]";
        if (words.size() != 2 && words.size() != 3) return refused(usage);
        command.verb = MarketCommand::Verb::Buy;
        if (words[1].size() != 32 || !CharacterGuidCodec::parse(words[1]))
            return refused("\"" + words[1] + "\" is not a listing id (32 hex digits). " + usage);
        command.listing = words[1];
        command.quantity = 1;
        if (words.size() == 3) {
            const auto quantity = quantity_of(words[2]);
            if (!quantity) return refused("\"" + words[2] + "\" is not a quantity (a whole number from 1). " + usage);
            command.quantity = *quantity;
        }
    } else if (ci_equals(verb, "tax")) {
        const std::string usage = "Usage: !market tax <percent 0-100>";
        if (words.size() != 2) return refused(usage);
        command.verb = MarketCommand::Verb::Tax;
        const auto percent = whole_number<uint32_t>(words[1]);
        if (!percent || *percent > 100) return refused("\"" + words[1] + "\" is not a percent (a whole number from 0 to 100). " + usage);
        command.percent = *percent;
    } else if (ci_equals(verb, "response")) {
        const std::string usage = "Usage: !market response <179|180|181|182> <code 1-19>";
        if (words.size() != 3) return refused(usage);
        command.verb = MarketCommand::Verb::Response;
        // The four answers the service writes with a response code: 179 update header, 180 purchase, 181 register item, 182 remove (Marketplace::force_response, net/marketplace.h).
        // Bounds from the codec: marketplace_codec.h:219-222 (the four fields), :64 and :82 (ErrorGeneric 1 .. ItemDisabled 19; SUCCESS (0) cannot be forced).
        constexpr uint32_t kFirstField = MarketplaceCodec::kHeaderUpdateResponseField;
        constexpr uint32_t kLastField = MarketplaceCodec::kRemovalResponseField;
        constexpr uint32_t kFirstCode = static_cast<uint32_t>(MarketplaceResponse::ErrorGeneric);
        constexpr uint32_t kLastCode = static_cast<uint32_t>(MarketplaceResponse::ItemDisabled);
        static_assert(kFirstField == 179 && kLastField == 182 && kFirstCode == 1 && kLastCode == 19,
                      "update the usage text of the response verb (\"<179|180|181|182> <code 1-19>\") with the codec");
        const auto field = whole_number<uint32_t>(words[1]);
        if (!field || *field < kFirstField || *field > kLastField) return refused("\"" + words[1] + "\" is not a marketplace answer (179, 180, 181 or 182). " + usage);
        const auto code = whole_number<uint32_t>(words[2]);
        if (!code || *code < kFirstCode || *code > kLastCode) return refused("\"" + words[2] + "\" is not a response code (a whole number from 1 to 19). " + usage);
        command.field = *field;
        command.code = *code;
    } else {
        return refused("No verb \"" + verb + "\". " + usage_line());
    }
    ParsedMarketCommand parsed;
    parsed.command = command;
    return parsed;
}

MarketplaceRegistrationWire registration_wire(const std::string& instance_id, uint64_t record, uint32_t quality, uint64_t creation_time,
                                              uint32_t quantity, uint64_t copper) {
    PlainItemWireState item;
    item.instance.id = instance_id;
    item.instance.variant = {record, 0};
    item.instance.quantity = quantity;
    item.instance.creation = aoc::items::ItemCreationState{quality, 0.0f, creation_time};
    item.quantity = quantity;
    item.quality = quality;
    item.creation_time = creation_time;
    MarketplaceRegistrationWire wire;
    wire.item = std::move(item);
    wire.quantity = static_cast<int32_t>(quantity);
    // One Money entry: the copper key and its CurrencyTierDef TypeId (marketplace_codec.h:kMoneyTier, :kCurrencyTierDefTypeId).
    wire.price = {{MarketplaceCodec::kMoneyTier, MarketplaceCodec::kCurrencyTierDefTypeId, copper}};
    wire.price_written = true;
    return wire;
}

BunchWriter registration_request(const MarketplaceRegistrationWire& wire) { return MarketplaceCodec::registration_parameters(wire); }

std::optional<MarketplacePurchaseWire> purchase_wire(const std::string& listing, int32_t quantity) {
    if (listing.size() != 32) return std::nullopt;
    const auto guid = CharacterGuidCodec::parse(listing);
    if (!guid) return std::nullopt;
    MarketplacePurchaseWire wire;
    wire.listing = *guid;
    wire.quantity = quantity;
    return wire;
}

BunchWriter purchase_request(const MarketplacePurchaseWire& wire) { return MarketplaceCodec::purchase_parameters(wire); }

std::optional<NodeTaxDetails> tax_wire(int64_t node, const std::vector<NodeTaxEntry>& rows, uint32_t percent) {
    const auto row = std::find_if(rows.begin(), rows.end(), [](const NodeTaxEntry& entry) { return entry.tag == kMarketplaceTaxTag; });
    if (row == rows.end()) return std::nullopt;
    NodeTaxEntry entry = *row;
    entry.tax_percent = static_cast<float>(percent) / 100.0f;
    entry.use_override = true;
    NodeTaxDetails wire;
    wire.node = node;
    wire.entries = {entry};
    return wire;
}

BunchWriter tax_request(const NodeTaxDetails& wire) { return NodeTaxCodec::set_tax_override_request(wire); }

}  // namespace aoc::marketplace_dev
