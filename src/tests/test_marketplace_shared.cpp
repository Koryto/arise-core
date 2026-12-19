// Two processes, one market (docs/marketplace.md): two Marketplace instances, each with its own Database pool and its own sink, on one
// database. What one lists, the other shows; the last unit goes to one buyer; a removal and a purchase of one listing do not both
// succeed; two sweeps mail an expired listing once. Everything is driven through the wire entry points (open, 798, 799, 802, 801,
// 803, 832, tick), never through the store.
//
// The listings are not in the service's memory any more: each Marketplace asks the store per request (the worker's reads, stepped by
// settle()), so a listing made by the other instance is seen by this one.
//
// StoreSink is the stored steps on the CURRENT IMarketplaceSink: expire, return_expired, and the real write path for 801-803 (plan_*
// builds the job as values, store() runs it with run_marketplace_write, one transaction on the process's own connection). The bags and
// the purses are left out of the job (the test characters have none); the money and the bags' revision are test_marketplace_async_writes'.
//
// All the waiting for a reply is in settle().
//
// Needs Postgres: skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/marketplace/net/marketplace.h"
#include "features/mail/storage/mail_store.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "features/marketplace/net/marketplace_write.h"
#include "features/marketplace/storage/marketplace_store_reads.h"
#include "features/marketplace/wire/marketplace_codec.h"
#include "protocol/emit/guid_hex.h"
#include "storage/postgres/schema.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::net;
using namespace aoc::protocol::emit;
namespace pg = aoc::storage::pg;

namespace {

constexpr uint64_t kOak = 0x63484c5856bcULL;
constexpr double kStart = 1'794'000'000.0;
constexpr double kThreeDays = 259200.0;
const std::string kSeller = "00000000000000000000000000000c01", kBuyerA = "00000000000000000000000000000c02",
                  kBuyerB = "00000000000000000000000000000c03";

int failures = 0;
void check(bool ok, const std::string& what) {
    if (ok) return;
    ++failures;
    std::cout << "  [FAIL] " << what << "\n";
}

struct Sent {
    uint32_t field = 0;
    BunchWriter bits;
};

aoc::items::ItemInstance stack(const std::string& id, uint32_t quantity) {
    aoc::items::ItemInstance out;
    out.id = id;
    out.variant = {kOak, 0};
    out.quantity = quantity;
    out.creation = aoc::items::ItemCreationState{1, 0.0f, 639055012390000000ULL};
    return out;
}

MarketplaceGuid words(const std::string& id) {
    MarketplaceGuid out{};
    for (size_t i = 0; i < 4; ++i) out[i] = static_cast<uint32_t>(std::stoul(id.substr(i * 8, 8), nullptr, 16));
    return out;
}

// The sink of ONE process: its own Database pool and store. The stored steps are the real ones minus the inventory and the money.
struct StoreSink final : IMarketplaceSink {
    // `process` tells the two processes of one case apart and `node` the cases: the ids each mints never meet.
    StoreSink(const std::string& url, unsigned process, int64_t node)
        : database(url), market_store(database), process(static_cast<unsigned>(node & 0xffff) * 16 + process) {}
    pg::Database database;
    pg::MarketplaceStore market_store;
    unsigned process;
    std::vector<Sent> sent;
    double now = kStart;
    uint32_t next = 1;
    std::map<std::string, MarketplaceCharacter> characters;
    std::map<std::pair<std::string, std::string>, MarketplaceHeld> holdings;
    std::vector<std::string> listed;  // ids of the listings this process stored
    unsigned purchases_done = 0, removals_done = 0, mails_done = 0;

    bool send_controller_rpc(const std::string&, uint32_t field, const BunchWriter& parameters) override {
        sent.push_back({field, parameters});
        return true;
    }
    std::vector<NodeTaxEntry> tax_rows(int64_t) override { return {}; }
    float tax_modifier(const std::string&, int64_t) override { return 1.0f; }
    std::string node_name(int64_t) override { return "Winstead"; }
    std::string player_name(const std::string& key) override { return key; }
    std::optional<double> distance_to_manager(const std::string&, uint64_t) override { return 300.0; }
    MarketplaceGuid new_guid() override { return {0xec77a3a8u, process, 0xa13374dfu, next++}; }
    std::vector<std::string> expire(double at) override { return market_store.expire(at); }
    std::vector<aoc::storage::pg::MarketplaceExpiredRow> expire_now(const std::string& seller, int64_t node, double at) override {
        return market_store.expire_now(seller, node, at);
    }
    std::optional<MarketplaceCharacter> character(const std::string& key) override {
        const auto it = characters.find(key);
        if (it == characters.end()) return std::nullopt;
        return it->second;
    }
    std::optional<MarketplaceHeld> held(const std::string& key, const std::string& instance) override {
        const auto it = holdings.find({key, instance});
        if (it == holdings.end()) return std::nullopt;
        return it->second;
    }
    bool locked(const std::string&, const std::string&) override { return false; }
    MarketplaceItemFacts item_facts(uint64_t item, uint32_t) override {
        if (item == kOak) return {true, "Oak Wood", 0, 1};
        return {};
    }
    // The stored steps are the REAL write path: the game thread's plan_* builds the job as values (the inventory and the purse are
    // left out: the characters have none), store() runs it as ONE transaction (run_marketplace_write) on this process's own connection.
    using Plan = aoc::marketplace::MarketplacePlan;
    static Plan planned(const std::string& client_key) {
        Plan plan;
        plan.status = aoc::marketplace::MarketplacePlanStatus::Planned;
        plan.stamps.client_key = client_key;
        return plan;
    }
    Plan plan_listing(const MarketplaceListingOrder& order) override {
        auto plan = planned(order.client_key);
        plan.job.character = order.character;
        plan.job.storefront = aoc::marketplace::MarketplaceWriteJob::Storefront{order.listing.node, order.character,
                                                                                 order.storefront_description, order.listing.issued_at};
        plan.job.insert = order.listing;
        return plan;
    }
    Plan plan_purchase(const MarketplacePurchaseOrder& order) override {
        auto plan = planned(order.client_key);
        plan.job.character = order.buyer;
        plan.job.take = aoc::marketplace::MarketplaceWriteJob::Take{order.listing.id, order.listing.node, order.quantity, order.now};
        plan.job.sale = pg::MarketplaceSaleRow{order.listing.id, order.listing.node, order.listing.seller, order.buyer,
                                               order.listing.item.variant.item_id, order.listing.item_name, order.quantity,
                                               order.listing.price, order.tax, order.now, true, 1};
        return plan;
    }
    Plan plan_removal(const MarketplaceRemovalOrder& order) override {
        auto plan = planned(order.client_key);
        plan.job.character = order.character;
        plan.job.removal = aoc::marketplace::MarketplaceWriteJob::Removal{order.listing.id, order.listing.node, order.character,
                                                                           static_cast<int32_t>(order.returned.quantity)};
        return plan;
    }
    aoc::marketplace::MarketplaceWriteResult store(const aoc::marketplace::MarketplaceWriteJob& job) override {
        auto out = aoc::marketplace::run_marketplace_write(database, job);
        if (out.outcome != aoc::marketplace::MarketplaceWriteOutcome::Done) return out;
        if (job.insert) listed.push_back(job.insert->id);
        if (job.take) ++purchases_done;
        if (job.removal) ++removals_done;
        return out;
    }
    // The real step (marketplace.inl marketplace_return_expired) minus the title and body texts.
    MarketplaceStored return_expired(const MarketplaceListing& listing, const std::string&, double cutoff) override {
        try {
            auto session = database.session();
            pg::Transaction transaction(session);
            const auto taken = pg::MarketplaceStore::take_expired(session, listing.id, cutoff);
            pg::MailRow mail;
            char id[33];
            std::snprintf(id, sizeof(id), "%08x%08x%016llx", 0x3a11u, process, static_cast<unsigned long long>(next++));
            mail.id = id;
            mail.character = listing.seller;
            mail.sender = "System";
            mail.title = "Marketplace listing expired";
            mail.issued_ms = static_cast<int64_t>(now * 1000.0);
            mail.expires_ms = mail.issued_ms + 30LL * 86400 * 1000;
            mail.kind = pg::MailKind::MarketplaceReturn;
            mail.listing_id = listing.id;
            mail.items.push_back({0, taken.item});
            pg::MailStore::insert(session, mail);
            transaction.commit();
        } catch (const pg::MarketplaceRefused&) {
            return MarketplaceStored::Gone;
        } catch (const std::exception&) {
            return MarketplaceStored::Failed;
        }
        ++mails_done;
        return MarketplaceStored::Done;
    }
    // The prefetch, the adoption and the re-reads of a write are not driven here: the stored steps are (the same stubs as an unused sink).
    bool bags_cached(const std::string&) override { return true; }
    void adopt_prefetched_bags(const std::string&, std::optional<aoc::items::InventorySnapshot>) override {}
    std::optional<aoc::items::InventorySnapshot> read_bags(const std::string&) override { return std::nullopt; }
    int64_t read_wallet(const aoc::marketplace::MarketplaceReread&) override { return 0; }
    std::optional<int32_t> unread_of(const std::string&) override { return std::nullopt; }
    std::vector<aoc::marketplace::MarketplaceReread> adopt_listing(const MarketplaceListingOrder&, const Plan&,
                                                                  const aoc::marketplace::MarketplaceWriteResult&) override {
        return {};
    }
    std::vector<aoc::marketplace::MarketplaceReread> adopt_purchase(const MarketplacePurchaseOrder&, const Plan&,
                                                                   const aoc::marketplace::MarketplaceWriteResult&) override {
        return {};
    }
    std::vector<aoc::marketplace::MarketplaceReread> adopt_removal(const MarketplaceRemovalOrder&, const Plan&,
                                                                  const aoc::marketplace::MarketplaceWriteResult&) override {
        return {};
    }
    std::optional<aoc::marketplace::MarketplaceReread> adopt_wallet_read(const aoc::marketplace::MarketplaceReread&, int64_t) override {
        return std::nullopt;
    }
    std::optional<aoc::marketplace::MarketplaceReread> begin_resync(const std::string&) override { return std::nullopt; }
    std::optional<aoc::marketplace::MarketplaceReread> begin_treasury_read(int64_t) override { return std::nullopt; }
    std::optional<aoc::marketplace::MarketplaceReread> adopt_resync(const std::string&, std::optional<aoc::items::InventorySnapshot>,
                                                                   const aoc::marketplace::MarketplaceReread&, int64_t) override {
        return std::nullopt;
    }
    std::optional<uint64_t> mail_generation(const std::string&) override { return std::nullopt; }
    std::optional<aoc::marketplace::MarketplaceReread> announce_unread(const std::string&, std::optional<uint64_t>,
                                                                      std::optional<int32_t>) override {
        return std::nullopt;
    }
    double now_unix() override { return now; }
    std::string new_item_id() override {
        char text[33];
        std::snprintf(text, sizeof(text), "%08x%08x%016x", 0xabc0u, process, next++);
        return text;
    }
    uint64_t now_ticks() override { return 640000000000000000ULL; }
};

// One process: its sink, its Marketplace and the connections it serves, all at the Manager of `node`.
struct Process {
    Process(const std::string& url, unsigned number, int64_t node, MarketplaceSettings settings = {})
        : sink(url, number, node), reads(url), node(node), actor(0x1000 + static_cast<uint64_t>(node & 0xffff)) {
        sink.characters["seller"] = {kSeller, "Seller", 10, true, 100000, true};
        sink.characters["buyer"] = {number == 1 ? kBuyerA : kBuyerB, number == 1 ? "BuyerA" : "BuyerB", 10, true, 100000, true};
        market.emplace(sink, reads, settings);
        for (const char* key : {"seller", "buyer"}) market->open(key, sink.characters[key].id, node, actor);
        market->settle();
        guid = *market->market_of(actor);
        sink.sent.clear();
    }
    StoreSink sink;
    pg::MarketplaceStoreReads reads;  // the worker's connection; the test steps its jobs itself (settle)
    int64_t node;
    uint64_t actor;
    std::optional<Marketplace> market;
    MarketplaceGuid guid{};

    // The replies come in sink.sent; settle() runs the market's queued reads and delivers them.
    void settle() { market->settle(); }

    const Sent* reply(uint32_t field) const {
        for (auto it = sink.sent.rbegin(); it != sink.sent.rend(); ++it)
            if (it->field == field) return &*it;
        return nullptr;
    }
    // 802 of the seller's stack `instance`, `quantity` Oak Wood at `price`.
    MarketplaceResponse list(const std::string& instance, int32_t quantity, uint64_t price) {
        sink.holdings[{"seller", instance}] = {stack(instance, static_cast<uint32_t>(quantity)), MarketplaceHeld::Where::Backpack};
        MarketplaceRegistrationWire request;
        request.market = guid;
        PlainItemWireState wire;
        wire.instance = stack(instance, static_cast<uint32_t>(quantity));
        wire.quantity = static_cast<uint32_t>(quantity);
        wire.quality = 1;
        wire.creation_time = 639055012390000000ULL;
        request.item = wire;
        request.quantity = quantity;
        request.price = {{MarketplaceCodec::kMoneyTier, MarketplaceCodec::kCurrencyTierDefTypeId, price}};
        request.price_written = true;
        sink.sent.clear();
        const auto w = MarketplaceCodec::registration_parameters(request);
        market->register_item("seller", kSeller, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kRegistrationResponseField);
        if (!sent) return MarketplaceResponse::ErrorGeneric;
        return MarketplaceCodec::read_registration_response(sent->bits.data(), sent->bits.bit_pos(), 0)->response;
    }
    // 801 by the process's buyer.
    MarketplaceResponse buy(const std::string& listing, int32_t quantity) {
        if (listing.size() != 32) return MarketplaceResponse::ErrorGeneric;  // nothing was listed: nothing to name
        sink.sent.clear();
        const auto w = MarketplaceCodec::purchase_parameters({guid, words(listing), quantity});
        market->purchase("buyer", sink.characters["buyer"].id, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kPurchaseResponseField);
        if (!sent) return MarketplaceResponse::ErrorGeneric;
        return MarketplaceCodec::read_purchase_response(sent->bits.data(), sent->bits.bit_pos(), 0)->response;
    }
    // 803 by the seller.
    MarketplaceResponse cancel(const std::string& listing) {
        if (listing.size() != 32) return MarketplaceResponse::ErrorGeneric;
        sink.sent.clear();
        const auto w = MarketplaceCodec::removal_parameters({guid, words(listing)});
        market->remove("seller", kSeller, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kRemovalResponseField);
        if (!sent) return MarketplaceResponse::ErrorGeneric;
        return MarketplaceCodec::read_removal_response(sent->bits.data(), sent->bits.bit_pos(), 0)->response;
    }
    // 799 / 832 / 798 as the buyer; nullopt when nothing came back.
    std::optional<MarketplaceHeadersWire> header_list() {
        sink.sent.clear();
        sink.now += 2;  // past the read gates' interval
        const auto w = MarketplaceCodec::headers_request_parameters({guid, 0});
        market->request_headers("buyer", sink.characters["buyer"].id, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kHeadersField);
        if (!sent) return std::nullopt;
        return MarketplaceCodec::read_headers(sent->bits.data(), sent->bits.bit_pos(), 0);
    }
    std::optional<MarketplaceHeadersWire> search(const std::string& text) {
        sink.sent.clear();
        sink.now += 2;
        MarketplaceSearchWire request;
        request.market = guid;
        request.search = text;
        request.rarity = MarketplaceCodec::kAnyRarity;
        const auto w = MarketplaceCodec::search_parameters(request);
        market->search("buyer", sink.characters["buyer"].id, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kHeadersField);
        if (!sent) return std::nullopt;
        return MarketplaceCodec::read_headers(sent->bits.data(), sent->bits.bit_pos(), 0);
    }
    std::optional<MarketplaceDataWire> storefront(const std::string& owner) {
        sink.sent.clear();
        sink.now += 2;
        const auto w = MarketplaceCodec::data_request_parameters({guid, words(owner)});
        market->request_data("buyer", sink.characters["buyer"].id, w.data(), w.bit_pos(), 0);
        settle();
        const auto* sent = reply(MarketplaceCodec::kDataField);
        if (!sent) return std::nullopt;
        return MarketplaceCodec::read_data(sent->bits.data(), sent->bits.bit_pos(), 0);
    }
    void tick() {
        market->tick();
        settle();
    }
};

int64_t scalar(pg::Database& database, const std::string& sql) { return database.session().exec(sql).integer(0, 0); }

// Both threads leave together, so the two purchases / the purchase and the removal really overlap.
void together(const std::function<void()>& first, const std::function<void()>& second) {
    std::atomic<bool> go{false};
    auto run = [&](const std::function<void()>& work) {
        while (!go.load()) std::this_thread::yield();
        work();
    };
    std::thread a(run, std::cref(first)), b(run, std::cref(second));
    go = true;
    a.join();
    b.join();
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_shared: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_shared");
    pg::Database setup(owned.url());
    pg::apply_schema(setup);
    for (const auto& [id, name] : {std::pair<std::string, std::string>{kSeller, "Seller"}, {kBuyerA, "BuyerA"}, {kBuyerB, "BuyerB"}})
        setup.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Fighter',10)", {id, name});

    // A lists; B, which was up before the listing, sees it on 799, 798 and 832, and both processes state one HeaderVersion.
    {
        constexpr int64_t node = 0x62d024b40001LL;
        Process a(owned.url(), 1, node), b(owned.url(), 2, node);
        check(a.list("00000000000000000000000000000a01", 5, 100) == MarketplaceResponse::Success, "A's listing is accepted");
        const auto at_a = a.header_list();
        const auto at_b = b.header_list();
        check(at_a && at_a->headers.size() == 1, "A's 799 carries its own storefront");
        check(at_b && at_b->headers.size() == 1, "B's 799 carries A's storefront");
        const auto front = b.storefront(kSeller);
        check(front && front->items.size() == 1 && front->items[0].price == 100, "B's 798 carries A's listing");
        const auto found = b.search("Oak");
        check(found && found->headers.size() == 1, "B's 832 for \"Oak\" finds A's listing");
        check(at_a && at_b && at_a->version == at_b->version, "A's 799 and B's 799 state one HeaderVersion");
        // A search result carries HeaderVersion 0, as retail's did: Lance f230 wrote it as 0 and tank f1160 omitted it
        // (docs/marketplace-wire-browse.md:122-124 and :134-135), so the 832 is not compared with the list's version.
        check(found && found->version == 0, "B's 832 states HeaderVersion 0 (SEEN f230, f1160)");
        std::cout << "  [case] a listing made by one process is seen by the other\n";
    }

    // The last unit: A's buyer and B's buyer buy it at the same time. One gets it, the other a refusal, and one sale is stored.
    {
        constexpr int64_t node = 0x62d024b40002LL;
        Process a(owned.url(), 1, node), b(owned.url(), 2, node);
        const auto made = a.list("00000000000000000000000000000a02", 1, 100);
        check(made == MarketplaceResponse::Success, "the one-unit listing is accepted (response " + std::to_string(static_cast<int>(made)) + ")");
        const std::string id = a.sink.listed.empty() ? std::string() : a.sink.listed.back();
        const auto front = b.storefront(kSeller);
        check(front && front->items.size() == 1, "B knows the listing before the race");
        MarketplaceResponse at_a{}, at_b{};
        together([&] { at_a = a.buy(id, 1); }, [&] { at_b = b.buy(id, 1); });
        check((at_a == MarketplaceResponse::Success) != (at_b == MarketplaceResponse::Success), "exactly one of the two buyers succeeds");
        check(a.sink.purchases_done + b.sink.purchases_done == 1, "exactly one purchase was stored");
        check(scalar(setup, "select count(*) from economy.marketplace_sales where listing_id = '" + id + "'") == 1, "one sale row");
        check(scalar(setup, "select count(*) from node.marketplace_listings where id = '" + id + "'") == 0, "the sold-out listing is gone");
        std::cout << "  [case] the race for the last unit has one winner\n";
    }

    // A removes while B buys: one of them wins, and the item does not come out twice (once to the seller, once to the buyer).
    {
        constexpr int64_t node = 0x62d024b40003LL;
        Process a(owned.url(), 1, node), b(owned.url(), 2, node);
        check(a.list("00000000000000000000000000000a03", 1, 100) == MarketplaceResponse::Success, "the listing is accepted");
        const std::string id = a.sink.listed.empty() ? std::string() : a.sink.listed.back();
        const auto front = b.storefront(kSeller);
        check(front && front->items.size() == 1, "B knows the listing before the race");
        MarketplaceResponse removed{}, bought{};
        together([&] { removed = a.cancel(id); }, [&] { bought = b.buy(id, 1); });
        check((removed == MarketplaceResponse::Success) != (bought == MarketplaceResponse::Success),
              "exactly one of the removal and the purchase succeeds");
        check(a.sink.removals_done + b.sink.purchases_done == 1, "the item left escrow once");
        check(scalar(setup, "select count(*) from economy.marketplace_sales where listing_id = '" + id + "'") == b.sink.purchases_done,
              "a sale row exists exactly when the purchase won");
        check(scalar(setup, "select count(*) from node.marketplace_listings where id = '" + id + "'") == 0, "the listing is gone");
        std::cout << "  [case] a removal and a purchase of one listing: one wins\n";
    }

    // Both sweep an expired listing: one mail.
    {
        constexpr int64_t node = 0x62d024b40004LL;
        MarketplaceSettings settings;
        settings.return_expired = true;
        std::string id;
        {
            Process lister(owned.url(), 1, node, settings);
            check(lister.list("00000000000000000000000000000a04", 3, 100) == MarketplaceResponse::Success, "the listing is accepted");
            if (!lister.sink.listed.empty()) id = lister.sink.listed.back();
        }
        Process a(owned.url(), 1, node, settings), b(owned.url(), 2, node, settings);
        a.sink.now = b.sink.now = kStart + kThreeDays + 100;
        together([&] { a.tick(); }, [&] { b.tick(); });
        // The sweep returns every listing due in the database, the first case's too: count this listing's mails.
        check(scalar(setup, "select count(*) from player.mail where kind = 2 and listing_id = '" + id + "'") == 1,
              "exactly one mail holds this listing's item");
        check(scalar(setup, "select count(*) from player.mail where kind = 2") == a.sink.mails_done + b.sink.mails_done,
              "every mail stored is one process's Done");
        check(scalar(setup, "select count(*) from node.marketplace_listings where node_guid = " + std::to_string(node)) == 0,
              "the listing left escrow");
        std::cout << "  [case] two sweeps of one expired listing send one mail\n";
    }

    if (failures) {
        std::cout << "test_marketplace_shared: " << failures << " check(s) FAILED\n";
        return 1;
    }
    std::cout << "test_marketplace_shared: all passed\n";
    return 0;
}
