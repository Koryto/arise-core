// The `!market` dev command's words and the requests it builds (features/marketplace/dev/marketplace_dev_command.h): the grammar and every refusal text, and each
// built request read back with the server's own readers (MarketplaceCodec::read_registration, ::read_purchase, NodeTaxCodec::read_set_tax_override) and equal to the
// intended wire. The service end of the same requests is test_marketplace.cpp, "the dev command's requests reach the purchase".
#include "features/marketplace/dev/marketplace_dev_command.h"

#include "protocol/emit/character_guid_codec.h"
#include "source_pins.h"

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace aoc::marketplace_dev;
using namespace aoc::protocol::emit;

namespace {

constexpr uint64_t kOak = 0x63484c5856bcULL;
const std::string kListing = "00000000000000000000000000000a01";

ParsedMarketCommand parse(std::vector<std::string> words) { return parse_market_command(words); }

void expect(std::vector<std::string> words, const MarketCommand& want) {
    const auto parsed = parse(std::move(words));
    assert(parsed.command && parsed.refusal.empty() && *parsed.command == want);
}

void expect_refusal(std::vector<std::string> words, const std::string& text) {
    const auto parsed = parse(std::move(words));
    assert(!parsed.command);
    if (parsed.refusal != text) std::cerr << "got:  " << parsed.refusal << "\nwant: " << text << "\n";
    assert(parsed.refusal == text);
}

void the_words() {
    MarketCommand open;
    expect({"open"}, open);
    expect({"OPEN"}, open);
    MarketCommand list;
    list.verb = MarketCommand::Verb::List;
    list.record = kOak;
    list.quantity = 20;
    list.copper = 100000;
    expect({"list", "0x63484c5856bc", "20", "100000"}, list);
    expect({"List", "0X63484C5856BC", "20", "100000"}, list);
    MarketCommand buy;
    buy.verb = MarketCommand::Verb::Buy;
    buy.listing = kListing;
    buy.quantity = 1;
    expect({"buy", kListing}, buy);
    buy.quantity = 5;
    expect({"buy", kListing, "5"}, buy);
    MarketCommand tax;
    tax.verb = MarketCommand::Verb::Tax;
    tax.percent = 100;
    expect({"tax", "100"}, tax);
    tax.percent = 0;
    expect({"tax", "0"}, tax);
    MarketCommand response;
    response.verb = MarketCommand::Verb::Response;
    response.field = 181;
    response.code = 13;
    expect({"response", "181", "13"}, response);
    expect({"RESPONSE", "181", "13"}, response);
    response.field = 179;
    response.code = 19;
    expect({"response", "179", "19"}, response);
    response.field = 182;
    response.code = 1;
    expect({"response", "182", "1"}, response);
}

void every_refusal() {
    const std::string usage = "Usage: !market " + std::string(kMarketUsage);
    expect_refusal({}, usage);
    expect_refusal({"sell"}, "No verb \"sell\". " + usage);
    expect_refusal({"open", "now"}, "Usage: !market open");

    const std::string list = "Usage: !market list <0xrecord> <quantity> <copper each>";
    expect_refusal({"list"}, list);
    expect_refusal({"list", "0x1", "2"}, list);
    expect_refusal({"list", "0x1", "2", "3", "4"}, list);
    expect_refusal({"list", "63484c5856bc", "20", "100"}, "\"63484c5856bc\" is not an item record (0x followed by hex digits). " + list);
    expect_refusal({"list", "0x", "20", "100"}, "\"0x\" is not an item record (0x followed by hex digits). " + list);
    expect_refusal({"list", "0xzz", "20", "100"}, "\"0xzz\" is not an item record (0x followed by hex digits). " + list);
    expect_refusal({"list", "0x1ffffffffffffffff", "20", "100"}, "\"0x1ffffffffffffffff\" is not an item record (0x followed by hex digits). " + list);
    expect_refusal({"list", "0x1", "0", "100"}, "\"0\" is not a quantity (a whole number from 1). " + list);
    expect_refusal({"list", "0x1", "-2", "100"}, "\"-2\" is not a quantity (a whole number from 1). " + list);
    expect_refusal({"list", "0x1", "2147483648", "100"}, "\"2147483648\" is not a quantity (a whole number from 1). " + list);
    expect_refusal({"list", "0x1", "2", "0"}, "\"0\" is not a price (whole copper from 1 each). " + list);
    expect_refusal({"list", "0x1", "2", "1.5"}, "\"1.5\" is not a price (whole copper from 1 each). " + list);

    const std::string buy = "Usage: !market buy <listing id> [quantity]";
    expect_refusal({"buy"}, buy);
    expect_refusal({"buy", kListing, "1", "2"}, buy);
    expect_refusal({"buy", "a01"}, "\"a01\" is not a listing id (32 hex digits). " + buy);
    expect_refusal({"buy", "0000000000000000000000000000zzzz"}, "\"0000000000000000000000000000zzzz\" is not a listing id (32 hex digits). " + buy);
    expect_refusal({"buy", kListing, "0"}, "\"0\" is not a quantity (a whole number from 1). " + buy);
    expect_refusal({"buy", kListing, "two"}, "\"two\" is not a quantity (a whole number from 1). " + buy);

    const std::string tax = "Usage: !market tax <percent 0-100>";
    expect_refusal({"tax"}, tax);
    expect_refusal({"tax", "1", "2"}, tax);
    expect_refusal({"tax", "101"}, "\"101\" is not a percent (a whole number from 0 to 100). " + tax);
    expect_refusal({"tax", "-1"}, "\"-1\" is not a percent (a whole number from 0 to 100). " + tax);
    expect_refusal({"tax", "12.5"}, "\"12.5\" is not a percent (a whole number from 0 to 100). " + tax);

    const std::string response = "Usage: !market response <179|180|181|182> <code 1-19>";
    const std::string not_field = " is not a marketplace answer (179, 180, 181 or 182). ";
    const std::string not_code = " is not a response code (a whole number from 1 to 19). ";
    expect_refusal({"response"}, response);
    expect_refusal({"response", "181"}, response);
    expect_refusal({"response", "181", "13", "1"}, response);
    expect_refusal({"response", "178", "13"}, "\"178\"" + not_field + response);
    expect_refusal({"response", "183", "13"}, "\"183\"" + not_field + response);
    expect_refusal({"response", "mail", "13"}, "\"mail\"" + not_field + response);
    expect_refusal({"response", "181", "0"}, "\"0\"" + not_code + response);
    expect_refusal({"response", "181", "20"}, "\"20\"" + not_code + response);
    expect_refusal({"response", "181", "-1"}, "\"-1\"" + not_code + response);
    expect_refusal({"response", "181", "CurrencyNotFound"}, "\"CurrencyNotFound\"" + not_code + response);
    assert(std::string(kMarketUsage).ends_with("| response <179|180|181|182> <code 1-19>"));
}

void a_registration_reads_back_as_intended() {
    // The partial stack: 5 of a stack of 20 is listed, and the item's own quantity is the 5.
    const auto wire = registration_wire(kListing, kOak, 3, 639055012390000000ULL, 5, 12345);
    const auto bits = registration_request(wire);
    const auto read = MarketplaceCodec::read_registration(bits.data(), bits.bit_pos(), 0);
    assert(read);
    assert(read->market == MarketplaceGuid{});
    assert(read->quantity == 5 && read->price_written);
    assert(read->price.size() == 1);
    assert(read->price[0].tier == MarketplaceCodec::kMoneyTier && read->price[0].type_id == MarketplaceCodec::kCurrencyTierDefTypeId &&
           read->price[0].value == 12345);
    assert(read->item && read->item->instance.id == kListing && read->item->instance.variant.item_id == kOak);
    assert(read->item->quantity == 5 && read->item->quality == 3 &&
           read->item->creation_time == 639055012390000000ULL);
    // decode_plain keeps the wire quantity (item->quantity) and not the instance's own, which the codec never writes.
    auto want = wire;
    want.item->instance.quantity = read->item->instance.quantity;
    assert(*read == want);
}

void a_purchase_reads_back_as_intended() {
    const auto wire = purchase_wire(kListing, 7);
    assert(wire && wire->market == MarketplaceGuid{} && wire->quantity == 7);
    assert(wire->listing == (MarketplaceGuid{0, 0, 0, 0xa01}));
    const auto bits = purchase_request(*wire);
    const auto read = MarketplaceCodec::read_purchase(bits.data(), bits.bit_pos(), 0);
    assert(read && *read == *wire);
    assert(!purchase_wire("a01", 1) && !purchase_wire("0000000000000000000000000000zzzz", 1));
}

void a_tax_reads_back_as_intended() {
    constexpr int64_t kNode = 0x62d024b45678;
    const std::vector<NodeTaxEntry> rows{{"NodeTax", 0x5429e6d0a8470000LL, 0, 0.1f, 1.0f, true, true},
                                         {"NodeTax.GoodsTax", 0x5429e6d0a8470000LL, 0, 0.5f, 1.0f, true, false},
                                         {"NodeTax.GoodsTax.MarketplaceTax", 0x5429e6d0a8470000LL, 7, 0.5f, 0.25f, true, false}};
    const auto wire = tax_wire(kNode, rows, 80);
    assert(wire && wire->node == kNode && wire->entries.size() == 1);
    const auto& entry = wire->entries[0];
    assert(entry.tag == kMarketplaceTaxTag && entry.tax_percent == 0.8f && entry.use_override);
    assert(entry.record_id == rows[2].record_id && entry.flat == 7 && entry.owning_percent == 0.25f && entry.unlocked);
    const auto bits = tax_request(*wire);
    const auto read = NodeTaxCodec::read_set_tax_override(bits.data(), bits.bit_pos(), 0);
    assert(read && read->node == kNode && read->entries.size() == 1);
    assert(read->entries[0].tag == entry.tag && read->entries[0].tax_percent == 0.8f && read->entries[0].use_override &&
           read->entries[0].record_id == entry.record_id && read->entries[0].flat == 7);
    // A table with no MarketplaceTax row has nothing to set.
    assert(!tax_wire(kNode, {rows[0], rows[1]}, 10));
    assert(tax_wire(kNode, rows, 0)->entries[0].tax_percent == 0.0f);
}

// Where GameServer calls the market from: the source text, read through AOC_REPO_ROOT (the way test_player_trade_call_sites does it), because GameServer is not a unit.
void the_call_sites() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto commands = without_comments(read_source(root / "src/net/game_server/marketplace_commands.inl"));
    const auto relay_text = read_source(root / "src/net/game_server/marketplace.inl") + "\n" + read_source(root / "src/net/game_server/marketplace.cpp");
    const auto relay = without_comments(relay_text);

    // The dev gate comes before each verb: the refusal text, then the parse, then the call each verb ends in.
    const auto gate = commands.find("is a dev command (AOC_DEV_TOOLS)");
    pin(gate != std::string::npos, "pin: the verbs' dev gate refuses with \"!market <verb> is a dev command (AOC_DEV_TOOLS)\"");
    const auto verbs = commands.find("verb == \"open\" || verb == \"list\" || verb == \"buy\" || verb == \"tax\" || verb == \"response\"");
    pin(verbs != std::string::npos && verbs < gate, "pin: the five verbs are recognised, and the dev gate is the first thing they meet");
    for (const char* call : {"marketplace_->open(", "marketplace_->register_item(", "marketplace_->purchase(", "node_taxes_->set_override(", "marketplace_->force_response("}) {
        pin(occurrences(commands, call) == 1, std::string("pin: `!market` calls ") + call + " once");
        pin(commands.find(call) > gate, std::string("pin: ") + call + " comes after the dev gate");
    }
    pin(occurrences(commands, "bits.data(), bits.bit_pos(), 0)") == 3, "pin: list, buy and tax hand the built bits to the RPC dispatch's own method (data, bit count, start 0)");
    pin(has(commands, "stored_.node_roles(cs.char_id).mayor"), "pin: the tax is the mayor's own: stored_.node_roles(char_id).mayor");
    // G2 (docs/marketplace.md "Server bodies and their guards"): the built requests carry the zero guid, so each verb names the connection's last-opened market itself.
    pin(occurrences(commands, "wire.market = marketplace_->last_guid(client_key)") == 1 && occurrences(commands, "wire->market = marketplace_->last_guid(client_key)") == 1,
        "pin: list and buy set the request's market from marketplace_->last_guid(client_key)");
    // No second purchase: nothing else in the command reaches the store's purchase step or builds a purchase order.
    pin(!has(commands, "store_purchase") && !has(commands, "MarketplacePurchaseOrder"), "pin: the command has no purchase of its own");

    // No store read on the game thread (docs: the dev verbs go through the worker): the command reaches the store only through Marketplace's
    // dev_* jobs, and the one store statement of the dev path (expire_now) sits in the relay's worker-side override.
    pin(!has(commands, "marketplace_store_") && !has(commands, "marketplace_reads_") && !has(commands, "MarketplaceStore") &&
            !has(commands, "reads_.") && !has(commands, "->listings(") && !has(commands, "->storefronts(") && !has(commands, "header_version(") &&
            !has(commands, "adopt_expired"),
        "pin: marketplace_commands.inl makes no direct store read: no store member, no Marketplace::listings / storefronts / header_version");
    for (const char* call : {"marketplace_->dev_market(", "marketplace_->dev_expire(", "marketplace_->dev_after_jobs("})
        pin(occurrences(commands, call) == 1, std::string("pin: `!market` calls ") + call + " once");
    pin(occurrences(commands, "marketplace_->dev_listings(") == 2, "pin: `!market list` reads the listings before and after through marketplace_->dev_listings(");
    // The answers of the worker's jobs come in a later tick, when the line's batch (run_gm_line's local, which `in.reply` pushes into) is
    // gone: no async path keeps `in.reply`; each holds the key through net/console/command_line.h later_reply and finds the connection again.
    {
        const auto flat = squash(commands);
        size_t bare = 0;
        for (size_t at = flat.find("in.reply"); at != std::string::npos; at = flat.find("in.reply", at + 1))
            if (flat.compare(at, 9, "in.reply(") != 0) ++bare;
        pin(bare == 0, "pin: `in.reply` is only ever called in place, never captured or stored (an async path would outlive the line's batch)");
        pin(occurrences(flat, "reply = reply_later") == 4, "pin: the four async paths (list, buy, expire, market) hold reply_later");
        pin(has(flat, "const auto reply_later = aoc::net::later_reply(client_key,"), "pin: reply_later is a later_reply of the client key");
        // ConsoleService::run returns only the line's batch: every async path answers it with one line of its own (accepted, running), or an
        // inbox run came back with "replies": [] (command_line.h ReplyRoute is the same defect).
        for (const char* call : {"marketplace_->register_item(", "marketplace_->purchase(", "marketplace_->dev_expire(", "marketplace_->dev_market("}) {
            const auto at = flat.find(call);
            const auto follows = flat.rfind("the answer follows", at);
            pin(at != std::string::npos && follows != std::string::npos && at - follows < 120,
                std::string("pin: the line's own batch carries a \"the answer follows\" line right before ") + call);
        }
        pin(has(flat, "clients_.find(key)") && has(flat, "send_chat_line(*client,"), "pin: reply_later finds the connection again and sends the chat line");
    }
    pin(has(commands, "within seconds"), "pin: `!market expire` says the mail comes within seconds, the expiry and the return are posted");
    pin(has(squash(commands), "expiry.count, label, expiry.back, label"),
        "pin: `!market expire` with the mail names how many expired now (expiry.count) and how many of the sender's expired listings come back (expiry.back)");
    // The default is keep (AOC_MARKETPLACE_EXPIRED, the user's rule of 2026-11-20): the reply with no mail promises none and says they stay, and
    // only an explicit `mail` sends listings back, so a missing or unknown value never does.
    pin(has(squash(commands), "they stay in escrow until you Cancel them on the Sell tab\", expiry.count, label"),
        "pin: `!market expire` without the mail says the listings stay in escrow until Cancel, and promises no mail");
    pin(has(squash(relay), "const bool mail_back = aoc::config::dev_settings::choice(\"AOC_MARKETPLACE_EXPIRED\") == \"mail\"; settings.return_expired = mail_back && mail_available();"),
        "pin: only an explicit AOC_MARKETPLACE_EXPIRED=mail (with the mail available) sets return_expired; any other value keeps listings in escrow");
    pin(has(squash(relay), "std::string(\"stay in escrow until Cancel\")") && !has(relay, "wait in escrow for Cancel"),
        "pin: the start line says expired listings stay in escrow until Cancel when they are not mailed back");
    const auto expire_now = between(relay, "GameServer::MarketplaceRelay::expire_now(const std::string& seller", "std::optional<std::string> GameServer::MarketplaceRelay::probation(", "expire_now");
    pin(has(squash(expire_now), "return server.marketplace_store_.expire_now(seller, node, now);"),
        "pin: the relay's expire_now is the one store statement of the dev expiry, run by the worker's job");
    pin(has(relay_text, "RUNS ON THE WORKER (the dev command's job)"), "pin: the relay's expire_now says it runs on the worker");
    // An expired listing's return (a worker step): the store's take_expired is given the cutoff the component passed -- the sweep's now minus the
    // grace, the dev verb's now -- never the clock, or the 7 days EXPIRED are not waited for (Marketplace::start_sweep decides them).
    const auto sink_return = between(relay, "GameServer::MarketplaceRelay::return_expired(\n    const aoc::net::MarketplaceListing& listing, const std::string& node_name, double cutoff)",
                                     "mail_generation(", "return_expired");
    pin(has(squash(sink_return), "return server.marketplace_return_expired(listing, node_name, cutoff);"),
        "pin: the sink's return_expired hands the component's cutoff on to marketplace_return_expired");
    const auto returned_by_mail = between(relay, "marketplace_return_expired(const aoc::net::MarketplaceListing& listing, const std::string& node, double cutoff) {",
                                          "aoc::net::MarketplaceStored GameServer::marketplace_return_closed(", "marketplace_return_expired");
    pin(has(squash(returned_by_mail), "MarketplaceStore::take_expired(session, listing.id, cutoff);") && !has(returned_by_mail, "take_expired(session, listing.id, static_cast"),
        "pin: marketplace_return_expired gives take_expired the cutoff it was passed, not the clock");
    // The grace is latched from its setting where the component is made. The struct's own default is 0 (a return at once), so a server
    // that loses this line (a merge) mails every listing back after its 3 days, and no test of the component notices.
    const auto started = between(relay, "void GameServer::marketplace_start() {", "marketplace_.emplace(marketplace_relay_, *marketplace_reads_, settings);", "marketplace_start");
    pin(has(squash(started), "settings.expired_grace_seconds = static_cast<double>(aoc::config::dev_settings::uint(\"AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS\"));"),
        "pin: marketplace_start sets settings.expired_grace_seconds from AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS before the component is made");

    // The one bend: a bot's reach is measured though no NPC is open on its connection. A client key is an ip:port and never begins with "bot:" (net/test_player.h test_player_key).
    const auto distance = between(relay, "std::optional<double> GameServer::MarketplaceRelay::distance_to_manager(", "aoc::protocol::emit::MarketplaceGuid GameServer::MarketplaceRelay::new_guid()", "distance_to_manager");
    pin(has(squash(distance), "if (!cs->bot && !server.npc_observed(*cs, actor)) return std::nullopt; return server.distance_to_trader(*cs, actor);"),
        "pin: distance_to_manager skips the open-on-this-connection check for cs->bot only, and still measures the distance");
    pin(has(relay_text, "no client key can"), "pin: the exception says why a client key cannot be a bot's");
    const auto test_player = read_source(root / "src/net/test_player_key.h");
    pin(has(test_player, "return \"bot:\" + name;"), "pin: the bot's key begins with \"bot:\", which an ip:port key never does");
    std::cout << "  [ok] the call sites\n";
}

}  // namespace

int main() {
    the_words();
    every_refusal();
    a_registration_reads_back_as_intended();
    a_purchase_reads_back_as_intended();
    a_tax_reads_back_as_intended();
    the_call_sites();
    std::cout << "test_marketplace_dev_command: OK\n";
    return 0;
}
