// The market's writes off the game thread (docs/marketplace.md "Storage"): 800-803 run as a prefetch job,
// a continuation that validates and plans from the bags in memory, a store job on the worker (run_marketplace_write, ONE transaction) and a
// continuation that adopts the result and answers. This test drives the REAL Marketplace, the REAL plan_*/MarketplaceAdoption and the REAL
// write on a database of its own, one hop at a time (Marketplace::settle_one), and puts what the game does in between into the gaps:
//
//   - bag_save_races_store_job: a game save lands between the plan and the store job: Stale, nothing stored, the bags and the purse read
//     again, the answer waits for that read, and the character's mark holds through it (a second write gets 3);
//   - commit_before_adopt_then_vendor_sale: a sale from the stale cache between the commit and the adoption is refused by the revision;
//     one item only exists afterwards, in the listing;
//   - logout_in_flight: the purse is debited once, nobody is answered; the relog finds the escrow and no item;
//   - relog_in_flight: the new connection gets the stored bags and its containers again, the purse equals the database, no answer;
//   - relog_second_write: the new connection's second write gets 3 and exactly one sale is stored;
//   - doubt_kills_connection: pg_terminate_backend at the COMMIT: ERROR_GENERIC after the re-read, bags and purse equal the database;
//   - stop_with_queued: the running store job commits, the queued one answers 17 and stores nothing;
//   - queue_full_801: a purchase finding the queue full answers 17 at once and posts no job;
//   - row_lock_timeout: a row lock held past the statement timeout (57014) answers 17, memory is unchanged, the next write is accepted.
//   - shopping_list*: client cart bursts, active/deferred duplicates, partial capacity/funds, a gone entry, session/market changes,
//     Stale resync before the next plan, shutdown and the shared deferred-intent bound. Every entry remains its own atomic sale.
// And the call site: marketplace.inl has no store_with_money and runs no store on the game thread (the source pin runs without a database).
//
// Needs AOC_DATABASE_URL for the scenarios (skipped without); a database of its own (OwnDatabase). Every check throws.
#include "features/marketplace/net/marketplace.h"
#include "features/marketplace/net/marketplace_adoption.h"
#include "features/marketplace/net/marketplace_plan.h"
#include "features/marketplace/net/marketplace_write.h"
#include "features/marketplace/storage/marketplace_store_reads.h"
#include "features/marketplace/wire/marketplace_codec.h"
#include "items/design_catalogs.h"
#include "protocol/emit/guid_hex.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::net;
using namespace aoc::protocol::emit;
using namespace aoc::marketplace;
using namespace aoc::items;
namespace pg = aoc::storage::pg;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kScroll = 0x5429e887847b04d1ULL;  // Consumable_Commission_Scroll_GatheringXP_T1: a plain item, 20 to a stack
constexpr double kStart = 1'794'000'000.0;
constexpr uint64_t kCreation = 639055012390000000ULL;
constexpr int64_t kPrice = 1000;
const char* const kWriterName = "aoc_async_writes_test";

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

MarketplaceGuid words(const std::string& id) {
    MarketplaceGuid out{};
    for (size_t i = 0; i < 4; ++i) out[i] = static_cast<uint32_t>(std::stoul(id.substr(i * 8, 8), nullptr, 16));
    return out;
}

ItemInstance scroll(const std::string& id, uint32_t quantity) {
    ItemInstance out;
    out.id = id;
    out.variant = {kScroll, 0};
    out.quantity = quantity;
    out.creation = ItemCreationState{1, 0.0f, kCreation};
    return out;
}

int64_t scalar(pg::Database& database, const std::string& sql, const pg::Parameters& params = {}) {
    return database.session().exec(sql, params).integer(0, 0);
}

std::string with_application_name(const std::string& url) {
    return url + (url.find('?') == std::string::npos && url.rfind("postgres", 0) == 0 ? "?" : url.rfind("postgres", 0) == 0 ? "&" : " ") +
           "application_name=" + kWriterName;
}

/// Polls pg_stat_activity until the writer's backend satisfies `where`; ends it when `kill`.
bool writer_when(pg::Database& database, const std::string& where, bool kill) {
    for (int attempt = 0; attempt < 200; ++attempt) {
        const std::string select = kill ? "pg_terminate_backend(pid)" : "pid";
        const auto found = database.session().exec(
            "select count(*) from (select " + select + " from pg_stat_activity where application_name = '" + std::string(kWriterName) +
            "' and datname = current_database() and " + where + ") k");
        if (found.integer(0, 0) > 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

struct Sent {
    uint32_t field = 0;
    BunchWriter bits;
};

/// One player: the game thread's memory of a connection.
struct Person {
    std::string id, name, key;
    bool online = false;
    int64_t purse = 0;
    uint64_t generation = 1;
    std::optional<InventorySnapshot> bags;
    int resent = 0;
};

/// The game thread's side and the worker's edges of ONE process, on one database: what GameServer's relay and marketplace.inl do, with a
/// map of people for the world. The plan and the adoption are the real ones; the store is the real write on the worker's connection.
struct World final : IMarketplaceSink {
    World(const std::string& url, pg::Database& admin_database, const DesignCatalogs& design, unsigned number)
        : admin(admin_database), writer(with_application_name(pg::reads_connection_url(url)), 1), catalogs(design), number(number), edges(*this),
          adoption(edges) {}

    pg::Database& admin;
    pg::Database writer;  // the worker's connection
    const DesignCatalogs& catalogs;
    unsigned number;
    std::map<std::string, Person> people;  // by character id
    std::map<std::string, std::string> by_key;
    std::vector<Sent> sent;
    uint32_t next = 1;
    int logins = 0;
    int64_t treasury = 0;
    uint64_t treasury_clock = 0;
    std::chrono::milliseconds statement_timeout{5000};
    std::function<void()> after_store;  // runs on the worker right after the real write (the game's moves between commit and adoption)
    std::atomic<int> stores{0};
    int64_t last_delta = 0;
    std::vector<NodeTaxEntry> taxes;
    std::vector<std::pair<std::string, uint64_t>> purchase_plans;

    // ---- the world ----
    struct Edges final : IMarketplaceAdoptionEdges {
        explicit Edges(World& owner) : w(owner) {}
        World& w;
        std::optional<std::string> connection_of(const std::string& character) const override {
            const auto it = w.people.find(character);
            if (it == w.people.end() || !it->second.online) return std::nullopt;
            return it->second.key;
        }
        std::optional<uint64_t> mail_generation(const std::string&) const override { return std::nullopt; }
        void announce_unread(const std::string&, int32_t) override {}
        std::optional<uint64_t> bags_revision(const std::string& character) const override {
            const auto it = w.people.find(character);
            if (it == w.people.end() || !it->second.bags) return std::nullopt;
            return it->second.bags->revision;
        }
        void put_bags(InventorySnapshot stored) override {
            auto& p = w.people[stored.owner_id];
            if (!p.online) return;
            if (!p.bags || stored.revision >= p.bags->revision) p.bags = std::move(stored);  // an older revision is ignored, as the cache does
        }
        void resend_containers(const std::string& client_key) override { ++w.people[w.by_key.at(client_key)].resent; }
        std::optional<uint64_t> purse_generation(const std::string& character) const override {
            const auto it = w.people.find(character);
            if (it == w.people.end() || !it->second.online) return std::nullopt;
            return it->second.generation;
        }
        void adopt_purse(const std::string& character, uint64_t, int64_t stored) override {
            auto& p = w.people[character];
            p.purse = stored;
            ++p.generation;
        }
        uint64_t treasury_generation(int64_t) const override { return w.treasury_clock; }
        void adopt_treasury(int64_t, int64_t stored) override {
            w.treasury = stored;
            ++w.treasury_clock;
        }
    } edges;
    MarketplaceAdoption adoption;

    Person& person(const std::string& id) { return people.at(id); }
    Person* online_by_key(const std::string& key) {
        const auto it = by_key.find(key);
        if (it == by_key.end()) return nullptr;
        auto& p = people.at(it->second);
        return p.online && p.key == key ? &p : nullptr;
    }
    /// Login: the bags and the purse are read from the store, as the server's login does; the purse generation moves.
    void login(const std::string& id, const std::string& name) {
        auto& p = people[id];
        p.id = id;
        p.name = name;
        p.key = "conn-" + name + "-" + std::to_string(++logins);
        p.online = true;
        auto session = admin.session();
        p.bags = PostgresInventoryRepository::load_stored(session, id);
        p.purse = pg::WalletStore(admin).adjust(id, kCopper, 0, aoc::test::kSeedMoney);
        ++p.generation;
        by_key[p.key] = id;
    }
    void logout(const std::string& id) {
        auto& p = people.at(id);
        p.online = false;
        p.bags.reset();
    }
    /// A person that only fills the worker's queue.
    void add_fake(const std::string& key, const std::string& id) {
        auto& p = people[id];
        p.id = id;
        p.name = key;
        p.key = key;
        p.online = true;
        p.purse = 1000;
        by_key[key] = id;
    }

    // ---- the sink: the reads of the world ----
    bool send_controller_rpc(const std::string&, uint32_t field, const BunchWriter& parameters) override {
        sent.push_back({field, parameters});
        return true;
    }
    std::vector<NodeTaxEntry> tax_rows(int64_t) override { return taxes; }
    float tax_modifier(const std::string&, int64_t) override { return 1.0f; }
    std::string node_name(int64_t) override { return "Winstead"; }
    std::string player_name(const std::string& key) override { return key; }
    std::optional<double> distance_to_manager(const std::string&, uint64_t) override { return 300.0; }
    MarketplaceGuid new_guid() override { return {0xec77a3a8u, number, 0xa13374dfu, next++}; }
    std::vector<std::string> expire(double) override { return {}; }
    std::vector<aoc::storage::pg::MarketplaceExpiredRow> expire_now(const std::string&, int64_t, double) override { return {}; }
    std::optional<int32_t> unread_of(const std::string&) override { return std::nullopt; }
    std::optional<uint64_t> mail_generation(const std::string&) override { return std::nullopt; }
    std::optional<MarketplaceReread> announce_unread(const std::string&, std::optional<uint64_t>, std::optional<int32_t>) override {
        return std::nullopt;
    }
    std::optional<MarketplaceCharacter> character(const std::string& key) override {
        const auto* p = online_by_key(key);
        if (!p) return std::nullopt;
        return MarketplaceCharacter{p->id, p->name, 10, true, static_cast<uint64_t>(p->purse), true};
    }
    std::optional<MarketplaceHeld> held(const std::string& key, const std::string& instance) override {
        const auto* p = online_by_key(key);
        if (!p || !p->bags) return std::nullopt;
        for (const auto& [slot, item] : p->bags->backpack)
            if (item.id == instance) return MarketplaceHeld{item, MarketplaceHeld::Where::Backpack, false, false};
        return std::nullopt;
    }
    bool locked(const std::string&, const std::string&) override { return false; }
    MarketplaceItemFacts item_facts(uint64_t item, uint32_t) override {
        if (item == kScroll) return {true, "Scroll", 0, 1};
        return {};
    }
    MarketplaceStored return_expired(const MarketplaceListing&, const std::string&, double) override { return MarketplaceStored::Failed; }
    double now_unix() override { return kStart; }
    std::string new_item_id() override { return id_of((static_cast<uint64_t>(number) << 40) + 0xbeef00000000ULL + next++); }
    uint64_t now_ticks() override { return kCreation + 1; }

    // ---- the bags: the cache, filled by the prefetch when it holds none ----
    bool bags_cached(const std::string& character) override { return people.at(character).bags.has_value(); }
    void adopt_prefetched_bags(const std::string& character, std::optional<InventorySnapshot> bags) override {
        if (bags) edges.put_bags(std::move(*bags));
        (void)character;
    }
    std::optional<InventorySnapshot> read_bags(const std::string& character) override { return read_stored_bags(writer, character); }

    // ---- the plan, as marketplace.inl's marketplace_plan_* ----
    MarketplaceBags bags_of(const std::string& character) {
        return MarketplaceBags{catalogs, people.at(character).bags, "Fighter", 10, [this] { return new_item_id(); }, kCopper};
    }
    MarketplaceStamps stamps(const std::string& key, const std::string& buyer, const std::string& seller) {
        MarketplaceStamps out;
        out.client_key = key;
        out.buyer_purse = edges.purse_generation(buyer);
        if (!seller.empty()) out.seller_purse = edges.purse_generation(seller);
        out.treasury = treasury_clock;
        return out;
    }
    bool plannable(const std::string& key, const std::string& character, std::string& what) {
        const auto* p = online_by_key(key);
        if (!p || p->id != character) what = "the character is not on the connection";
        return what.empty();
    }
    MarketplacePlan plan_listing(const MarketplaceListingOrder& order) override {
        MarketplacePlan plan;
        if (!plannable(order.client_key, order.character, plan.what)) return plan;
        plan = aoc::marketplace::plan_listing(bags_of(order.character), {order.character, order.listing, order.taken, order.quantity, order.fee,
                                                                         order.storefront_description});
        plan.stamps = stamps(order.client_key, order.character, {});
        last_delta = plan.job.delta;
        return plan;
    }
    MarketplacePlan plan_purchase(const MarketplacePurchaseOrder& order) override {
        MarketplacePlan plan;
        if (!plannable(order.client_key, order.buyer, plan.what)) return plan;
        PurchaseStep step;
        step.buyer = order.buyer;
        step.listing = order.listing;
        step.quantity = order.quantity;
        step.subtotal = order.subtotal;
        step.tax = order.tax;
        step.granted = order.granted;
        step.pay_now = order.proceeds == MarketplaceProceeds::Wallet;
        step.credited = static_cast<int64_t>(order.tax);
        step.now = order.now;
        plan = aoc::marketplace::plan_purchase(bags_of(order.buyer), step);
        purchase_plans.emplace_back(order.listing.id, people.at(order.buyer).bags->revision);
        plan.stamps = stamps(order.client_key, order.buyer, step.pay_now ? order.listing.seller : std::string());
        last_delta = plan.job.delta;
        return plan;
    }
    MarketplacePlan plan_removal(const MarketplaceRemovalOrder& order) override {
        MarketplacePlan plan;
        if (!plannable(order.client_key, order.character, plan.what)) return plan;
        plan = aoc::marketplace::plan_removal(bags_of(order.character), {order.character, order.listing, order.returned});
        plan.stamps = stamps(order.client_key, order.character, {});
        return plan;
    }

    // ---- the store, on the worker ----
    MarketplaceWriteResult store(const MarketplaceWriteJob& job) override {
        auto result = run_marketplace_write(writer, job, statement_timeout);
        ++stores;
        if (after_store) after_store();
        return result;
    }
    int64_t read_wallet(const MarketplaceReread& read) override {
        return read.kind == MarketplaceReread::Kind::Treasury ? read_stored_treasury(writer, read.node)
                                                              : read_stored_purse(writer, read.character, read.currency);
    }

    // ---- the adoption, as marketplace.inl's marketplace_adopt_* ----
    void adopt_purse_of(const std::string& character, std::optional<uint64_t> planned, const std::optional<int64_t>& balance,
                        std::vector<MarketplaceReread>& rereads) {
        if (!balance) return;
        if (const auto adopted = adoption.adopt_purse(character, kCopper, planned, *balance); adopted.reread) rereads.push_back(*adopted.reread);
    }
    BagsFate adopt_bags_of(const std::string& character, const MarketplacePlan& plan, const MarketplaceWriteResult& result) {
        auto stored = plan.after;
        if (result.bag_revision) stored.revision = *result.bag_revision;
        return adoption.adopt_bags(character, plan.stamps.client_key, std::move(stored));
    }
    std::vector<MarketplaceReread> adopt_listing(const MarketplaceListingOrder& order, const MarketplacePlan& plan,
                                                 const MarketplaceWriteResult& result) override {
        std::vector<MarketplaceReread> rereads;
        adopt_purse_of(order.character, plan.stamps.buyer_purse, result.buyer_balance, rereads);
        adopt_bags_of(order.character, plan, result);
        return rereads;
    }
    std::vector<MarketplaceReread> adopt_purchase(const MarketplacePurchaseOrder& order, const MarketplacePlan& plan,
                                                  const MarketplaceWriteResult& result) override {
        std::vector<MarketplaceReread> rereads;
        adopt_purse_of(order.buyer, plan.stamps.buyer_purse, result.buyer_balance, rereads);
        if (plan.job.credited > 0 && result.treasury)
            if (const auto adopted = adoption.adopt_treasury(order.listing.node, plan.stamps.treasury, *result.treasury); adopted.reread)
                rereads.push_back(*adopted.reread);
        adopt_bags_of(order.buyer, plan, result);
        if (plan.job.pay_seller != 0 && result.seller_balance)
            adopt_purse_of(order.listing.seller, plan.stamps.seller_purse, result.seller_balance, rereads);
        return rereads;
    }
    std::vector<MarketplaceReread> adopt_removal(const MarketplaceRemovalOrder& order, const MarketplacePlan& plan,
                                                 const MarketplaceWriteResult& result) override {
        adopt_bags_of(order.character, plan, result);
        return {};
    }
    std::optional<MarketplaceReread> adopt_wallet_read(const MarketplaceReread& read, int64_t stored) override {
        return adoption.adopt_read(read, stored).reread;
    }
    std::optional<MarketplaceReread> begin_resync(const std::string& character) override {
        return adoption.begin_purse_read(character, kCopper);
    }
    std::optional<MarketplaceReread> begin_treasury_read(int64_t node) override { return adoption.begin_treasury_read(node); }
    std::optional<MarketplaceReread> adopt_resync(const std::string& character, std::optional<InventorySnapshot> bags,
                                                  const MarketplaceReread& purse, int64_t stored_purse) override {
        return adoption.adopt_resync(character, std::move(bags), purse, stored_purse).reread;
    }
};

/// One scenario: its own characters, node and Marketplace on the shared database.
struct Case {
    Case(const std::string& url, pg::Database& database, const DesignCatalogs& catalogs, unsigned number, MarketplaceSettings settings = {})
        : admin(database),
          world(url, database, catalogs, number),
          reads(url),
          node(0x62d024b40000LL + number),
          actor(0x1000 + number),
          seller(id_of(0x100000 + number * 16 + 1)),
          buyer(id_of(0x100000 + number * 16 + 2)),
          wallets(database),
          repository(database) {
        for (const auto& [id, name] : {std::pair<std::string, std::string>{seller, "Seller"}, {buyer, "Buyer"}}) {
            admin.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Fighter',10)", {id, name});
            wallets.adjust(id, kCopper, 100000, aoc::test::kSeedMoney);
            InventorySnapshot first;
            first.owner_id = id;
            first.class_name = "Fighter";
            first.backpack_capacity = 10;
            first.starting_equipment_granted = true;
            if (id == seller) first.backpack.emplace(0, scroll(stack_id(), 20));
            repository.save_from(first, 0);
        }
        world.login(seller, "Seller");
        world.login(buyer, "Buyer");
        market.emplace(world, reads, settings);
        open(seller);
        open(buyer);
    }
    pg::Database& admin;
    World world;
    pg::MarketplaceStoreReads reads;
    int64_t node;
    uint64_t actor;
    std::string seller, buyer;
    pg::WalletStore wallets;
    PostgresInventoryRepository repository;
    std::optional<Marketplace> market;
    MarketplaceGuid guid{};

    std::string stack_id() const { return id_of(0x200000 + (node & 0xffff) * 16 + 1); }
    std::string key_of(const std::string& id) { return world.person(id).key; }

    /// The connection opens the market; `settle_queue` false leaves the jobs queued (a write in flight stays in flight).
    void open(const std::string& id, bool settle_queue = true) {
        market->open(key_of(id), id, node, actor);
        if (settle_queue) market->settle();
        guid = *market->market_of(actor);
        world.sent.clear();
    }
    /// Runs the queue until it is empty; the number of hops it took.
    int settle_all() {
        int hops = 0;
        while (market->settle_one()) ++hops;
        return hops;
    }
    const Sent* reply(uint32_t field) const {
        for (auto it = world.sent.rbegin(); it != world.sent.rend(); ++it)
            if (it->field == field) return &*it;
        return nullptr;
    }
    std::optional<MarketplaceResponse> registration_response() const {
        const auto* s = reply(MarketplaceCodec::kRegistrationResponseField);
        if (!s) return std::nullopt;
        return MarketplaceCodec::read_registration_response(s->bits.data(), s->bits.bit_pos(), 0)->response;
    }
    std::optional<MarketplaceResponse> purchase_response() const {
        const auto* s = reply(MarketplaceCodec::kPurchaseResponseField);
        if (!s) return std::nullopt;
        return MarketplaceCodec::read_purchase_response(s->bits.data(), s->bits.bit_pos(), 0)->response;
    }
    std::optional<MarketplaceResponse> removal_response() const {
        const auto* s = reply(MarketplaceCodec::kRemovalResponseField);
        if (!s) return std::nullopt;
        return MarketplaceCodec::read_removal_response(s->bits.data(), s->bits.bit_pos(), 0)->response;
    }

    /// Posts the 802 of the seller's held `instance`, `quantity` of it, at kPrice; nothing runs yet.
    void post_listing(const std::string& instance, int32_t quantity, const std::string& as_character = std::string()) {
        const std::string who = as_character.empty() ? seller : as_character;
        const auto held = world.held(key_of(who), instance);
        check(held.has_value(), "the seller holds " + instance);
        MarketplaceRegistrationWire request;
        request.market = guid;
        PlainItemWireState wire;
        wire.instance = held->item;
        wire.quantity = static_cast<uint32_t>(quantity);
        wire.quality = 1;
        wire.creation_time = kCreation;
        request.item = wire;
        request.quantity = quantity;
        request.price = {{MarketplaceCodec::kMoneyTier, MarketplaceCodec::kCurrencyTierDefTypeId, static_cast<uint64_t>(kPrice)}};
        request.price_written = true;
        world.sent.clear();
        const auto w = MarketplaceCodec::registration_parameters(request);
        market->register_item(key_of(who), who, w.data(), w.bit_pos(), 0);
    }
    void post_purchase(const std::string& as, const std::string& listing, int32_t quantity) {
        world.sent.clear();
        const auto w = MarketplaceCodec::purchase_parameters({guid, words(listing), quantity});
        market->purchase(key_of(as), as, w.data(), w.bit_pos(), 0);
    }
    /// The id of the seller's newest listing in the store.
    std::string listing_id() {
        return admin.session().exec("select id from node.marketplace_listings where seller_id = $1 order by issued_at desc, id desc limit 1",
                                    {seller}).text(0, 0);
    }
    /// A finished listing of `quantity` scrolls from the seller's stack.
    std::string list_now(int32_t quantity) {
        post_listing(stack_id(), quantity);
        settle_all();
        check(registration_response() == MarketplaceResponse::Success, "the listing is accepted");
        return listing_id();
    }

    // ---- what the store holds ----
    int64_t stored_purse(const std::string& id) { return wallets.adjust(id, kCopper, 0, aoc::test::kSeedMoney); }
    std::optional<InventorySnapshot> stored_bags(const std::string& id) {
        auto session = admin.session();
        return PostgresInventoryRepository::load_stored(session, id);
    }
    int64_t listings() { return scalar(admin, "select count(*) from node.marketplace_listings where node_guid = " + std::to_string(node)); }
    int64_t sales() {
        return scalar(admin, "select count(*) from economy.marketplace_sales where node_guid = " + std::to_string(node));
    }
    /// Scrolls in the seller's stored bags plus the listings' escrow: the item may exist once.
    int64_t scrolls_of_seller() {
        int64_t total = 0;
        if (const auto bags = stored_bags(seller))
            for (const auto& [slot, item] : bags->backpack) total += item.quantity;
        return total + scalar(admin, "select coalesce(sum(quantity), 0) from node.marketplace_listings where seller_id = '" + seller + "'");
    }
    /// Memory equals the store: the bags' contents and revision, the purse.
    void memory_equals_store(const std::string& id, const std::string& what) {
        const auto& p = world.person(id);
        const auto stored = stored_bags(id);
        check(p.bags && stored && p.bags->backpack == stored->backpack && p.bags->revision == stored->revision,
              what + ": the bags in memory equal the stored ones");
        check(p.purse == stored_purse(id), what + ": the purse in memory (" + std::to_string(p.purse) + ") equals the stored one (" +
                                               std::to_string(stored_purse(id)) + ")");
    }
};

// ---- the scenarios ----

constexpr uint64_t kCertificate = 0x5429e877c3f60023ULL;  // exported Vhalgadim Commodity Certificate
constexpr int64_t kCartPrice = 4500, kCartTax = 450;

MarketplaceSettings cart_settings() {
    MarketplaceSettings settings;
    settings.proceeds = MarketplaceProceeds::Wallet;
    return settings;
}

std::vector<pg::MarketplaceListingRow> seed_cart(Case& c, unsigned entries = 3, bool mixed = false) {
    c.world.taxes = {{"NodeTax", 0, 0, 0.1f, 1.0f, true, true}};
    std::vector<pg::MarketplaceListingRow> listings;
    for (unsigned i = 0; i < entries; ++i) {
        pg::MarketplaceListingRow row;
        row.id = id_of(0xc00000 + c.world.number * 16 + i);
        row.node = c.node;
        row.seller = c.seller;
        row.seller_name = "Seller";
        row.item = scroll(id_of(0xa00000 + c.world.number * 16 + i), mixed && i == 1 ? 3 : 1);
        row.item.variant.item_id = mixed && i == 1 ? kScroll : kCertificate;
        row.item.creation->quality = row.item.variant.item_id == kCertificate ? 71 : 1;
        row.item_name = row.item.variant.item_id == kCertificate ? "Vhalgadim Commodity Certificate" : "Scroll";
        row.price = kCartPrice;
        row.issued_at = kStart - 1;
        row.expires_at = kStart + 1000;
        listings.push_back(row);
    }
    auto session = c.admin.session();
    pg::Transaction transaction(session);
    pg::MarketplaceStore::ensure_storefront(session, c.node, c.seller, "Seller's Storefront", kStart - 1);
    for (const auto& row : listings) pg::MarketplaceStore::insert_listing(session, row);
    transaction.commit();
    return listings;
}

void send_cart_entry(Case& c, const std::string& listing, const std::string& buyer = {}) {
    const auto& character = buyer.empty() ? c.buyer : buyer;
    const auto wire = MarketplaceCodec::purchase_parameters({c.guid, words(listing), 1});
    c.market->purchase(c.key_of(character), character, wire.data(), wire.bit_pos(), 0);
}

unsigned cart_replies(const Case& c, MarketplaceResponse response, const std::string& listing = {}) {
    unsigned count = 0;
    for (const auto& sent : c.world.sent) {
        if (sent.field != MarketplaceCodec::kPurchaseResponseField) continue;
        const auto reply = MarketplaceCodec::read_purchase_response(sent.bits.data(), sent.bits.bit_pos(), 0);
        check(reply.has_value(), "each cart response decodes");
        if (reply->response == response && (listing.empty() || reply->listing == words(listing))) ++count;
    }
    return count;
}

void check_cart_units(Case& c, unsigned units, unsigned listings_left, int64_t buyer_before, int64_t seller_before,
                      const std::string& what) {
    unsigned received = 0;
    std::set<std::string> instances;
    const auto stored = *c.stored_bags(c.buyer);
    for (const auto& [slot, item] : stored.backpack) {
        if (item.variant.item_id != kCertificate) continue;
        check(item.quantity == 1 && item.creation && item.creation->quality == 71 && instances.insert(item.id).second,
              what + ": separate Legendary certificate instances");
        received += item.quantity;
    }
    check(received == units && c.sales() == units && c.listings() == listings_left, what + ": received units and sales/listings agree");
    check(c.stored_purse(c.buyer) == buyer_before - units * (kCartPrice + kCartTax) &&
          c.stored_purse(c.seller) == seller_before + units * kCartPrice, what + ": only delivered units move money");
    check(read_stored_treasury(c.admin, c.node) == units * kCartTax && c.world.treasury == units * kCartTax,
          what + ": only delivered units credit treasury");
    check(scalar(c.admin, "select coalesce(sum(quantity),0) from item.ledger_entries where character_id=$1 and reason='marketplace_buy'", {c.buyer}) == units,
          what + ": item ledger agrees");
    check(scalar(c.admin, "select coalesce(sum(delta),0) from economy.money_ledger where holder=$1 and reason='marketplace_buy'", {c.buyer}) ==
              -static_cast<int64_t>(units) * (kCartPrice + kCartTax), what + ": money ledger agrees");
    c.memory_equals_store(c.buyer, what + " buyer");
    c.memory_equals_store(c.seller, what + " seller");
}

// The retail client's confirmed cart sends one 801 per listing without waiting
// for a 180 between entries (docs/marketplace.md, "Buying a shopping list").
// Three nonstackable certificates are three listing GUIDs, each with quantity1.
void shopping_list(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs, unsigned number, bool mixed) {
    constexpr uint64_t certificate = kCertificate;
    check(catalogs.definitions.at(certificate).max_stack_size == 1, "real certificate has max stack1");
    Case c(url, db, catalogs, number, cart_settings());
    const unsigned entries = mixed ? 2 : 3;
    const auto listings = seed_cart(c, entries, mixed);
    const int64_t before_buyer = c.stored_purse(c.buyer), before_seller = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : listings) {
        const auto wire = MarketplaceCodec::purchase_parameters({c.guid, words(row.id), static_cast<int32_t>(row.item.quantity)});
        c.market->purchase(c.key_of(c.buyer), c.buyer, wire.data(), wire.bit_pos(), 0);
    }
    c.settle_all();
    const auto stored = *c.stored_bags(c.buyer);
    uint32_t certificates = 0, scrolls = 0;
    std::set<std::string> instances;
    for (const auto& [slot, item] : stored.backpack) {
        check(instances.insert(item.id).second, "cart arrival IDs are distinct");
        if (item.variant.item_id == certificate) {
            check(item.quantity == 1 && item.creation && item.creation->quality == 71, "certificate remains one Legendary item per cell");
            certificates += item.quantity;
        } else if (item.variant.item_id == kScroll) scrolls += item.quantity;
        else check(false, "cart delivered only the selected definitions");
    }
    unsigned successes = 0, refusals = 0;
    for (const auto& sent : c.world.sent) {
        if (sent.field != MarketplaceCodec::kPurchaseResponseField) continue;
        const auto response = MarketplaceCodec::read_purchase_response(sent.bits.data(), sent.bits.bit_pos(), 0);
        check(response.has_value(), "each cart reply decodes");
        if (response->response == MarketplaceResponse::Success) ++successes;
        else ++refusals;
    }
    std::cout << "  [cart] mixed=" << mixed << " successes=" << successes << " refusals=" << refusals
              << " certificates=" << certificates << " scrolls=" << scrolls << " sales=" << c.sales()
              << " debit=" << before_buyer - c.stored_purse(c.buyer) << " listings_left=" << c.listings() << "\n";
    check(certificates == (mixed ? 1u : 3u) && scrolls == (mixed ? 3u : 0u), "every selected cart entry arrives, including entries after the first");
    const int64_t units = mixed ? 4 : 3, subtotal = 4500 * units, tax = 450 * units;
    check(successes == entries && refusals == 0 && c.sales() == entries && c.listings() == 0, "each distinct listing has exactly one successful sale");
    check(c.stored_purse(c.buyer) == before_buyer - subtotal - tax && c.stored_purse(c.seller) == before_seller + subtotal,
          "cart buyer and seller balances agree with all delivered units");
    check(read_stored_treasury(db, c.node) == tax && c.world.treasury == tax, "cart treasury is stored and adopted");
    check(scalar(db, "select sum(quantity) from economy.marketplace_sales where node_guid=$1", {std::to_string(c.node)}) == units &&
          scalar(db, "select sum(tax) from economy.marketplace_sales where node_guid=$1", {std::to_string(c.node)}) == tax,
          "sale ledger quantities and tax agree");
    check(scalar(db, "select sum(quantity) from item.ledger_entries where character_id=$1 and reason='marketplace_buy'", {c.buyer}) == units,
          "item ledger arrival total agrees");
    check(scalar(db, "select sum(delta) from economy.money_ledger where holder=$1 and reason='marketplace_buy'", {c.buyer}) == -subtotal-tax &&
          scalar(db, "select sum(delta) from economy.money_ledger where holder=$1 and reason='marketplace_sale'", {c.seller}) == subtotal,
          "money ledgers agree");
    c.memory_equals_store(c.buyer, "shopping-list buyer");
    c.memory_equals_store(c.seller, "shopping-list seller");
    std::cout << "  [ok] shopping_list mixed=" << mixed << "\n";
}

void shopping_list_duplicates(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 13, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    send_cart_entry(c, rows[0].id);
    send_cart_entry(c, rows[0].id);  // duplicate of the active entry
    send_cart_entry(c, rows[1].id);
    send_cart_entry(c, rows[1].id);  // duplicate of a deferred entry
    send_cart_entry(c, rows[2].id);
    check(cart_replies(c, MarketplaceResponse::RequestAlreadyInProgress, rows[0].id) == 1 &&
          cart_replies(c, MarketplaceResponse::RequestAlreadyInProgress, rows[1].id) == 1 && c.sales() == 0,
          "active and queued duplicates each get one early refusal and no early sale");
    c.settle_all();
    for (const auto& row : rows) check(cart_replies(c, MarketplaceResponse::Success, row.id) == 1, "each distinct entry succeeds once");
    check(cart_replies(c, MarketplaceResponse::RequestAlreadyInProgress) == 2, "duplicates are answered exactly once");
    check_cart_units(c, 3, 0, buyer_before, seller_before, "duplicate cart");
    std::cout << "  [ok] shopping_list_duplicates\n";
}

void shopping_list_budget(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs, bool one_cell) {
    Case c(url, db, catalogs, one_cell ? 14 : 15, cart_settings());
    const auto rows = seed_cart(c);
    if (one_cell) {
        auto bags = *c.stored_bags(c.buyer);
        for (uint32_t cell = 1; cell < bags.backpack_capacity; ++cell)
            bags.backpack.emplace(cell, scroll(id_of(0xf00000 + cell), 1));
        c.repository.save_from(bags, bags.revision);
    } else {
        c.wallets.adjust(c.buyer, kCopper, kCartPrice + kCartTax - c.stored_purse(c.buyer), aoc::test::kSeedMoney);
    }
    c.market->forget(c.key_of(c.buyer));
    c.world.logout(c.buyer);
    c.world.login(c.buyer, "Buyer");
    c.open(c.buyer);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    for (const auto& row : rows) send_cart_entry(c, row.id);
    c.settle_all();
    check(cart_replies(c, MarketplaceResponse::Success, rows[0].id) == 1, "the affordable first entry succeeds");
    const auto refusal = one_cell ? MarketplaceResponse::InventoryFull : MarketplaceResponse::CurrencyNotFound;
    for (size_t i = 1; i < rows.size(); ++i)
        check(cart_replies(c, refusal, rows[i].id) == 1, "later entries are refused against the adopted bag/wallet");
    check_cart_units(c, 1, 2, buyer_before, seller_before, one_cell ? "one-cell cart" : "one-payment cart");
    std::cout << "  [ok] shopping_list_budget one_cell=" << one_cell << "\n";
}

void shopping_list_gone_first(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 16, cart_settings());
    const auto rows = seed_cart(c);
    {
        auto session = db.session();
        pg::Transaction transaction(session);
        pg::MarketplaceStore::remove(session, rows[0].id, c.node, c.seller, 1);
        transaction.commit();
    }
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : rows) send_cart_entry(c, row.id);
    c.settle_all();
    check(cart_replies(c, MarketplaceResponse::ItemNotFound, rows[0].id) == 1, "gone first entry is refused once");
    for (size_t i = 1; i < rows.size(); ++i) check(cart_replies(c, MarketplaceResponse::Success, rows[i].id) == 1, "valid later entry still succeeds");
    check_cart_units(c, 2, 0, buyer_before, seller_before, "gone-first cart");
    std::cout << "  [ok] shopping_list_gone_first\n";
}

void shopping_list_relog(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 17, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : rows) send_cart_entry(c, row.id);
    check(c.market->settle_one() && c.world.purchase_plans.size() == 1 && c.world.stores == 0, "first cart entry is planned, not stored");
    const auto old_key = c.key_of(c.buyer);
    c.world.logout(c.buyer);
    c.market->forget(old_key);
    c.world.login(c.buyer, "Buyer");
    c.open(c.buyer, false);
    send_cart_entry(c, rows[1].id);
    check(cart_replies(c, MarketplaceResponse::RequestAlreadyInProgress, rows[1].id) == 1, "new session cannot append a distinct entry to the old cart");
    c.settle_all();
    check(c.world.purchase_plans.size() == 1 && cart_replies(c, MarketplaceResponse::Success) == 0,
          "old queued entries are cancelled and the old connection gets no success reply");
    check(c.world.person(c.buyer).resent > 0, "the committed first entry re-delivers containers to the new connection");
    check_cart_units(c, 1, 2, buyer_before, seller_before, "relogged cart");
    std::cout << "  [ok] shopping_list_relog\n";
}

void shopping_list_reopen(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs, bool other_market) {
    Case c(url, db, catalogs, other_market ? 19 : 18, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : rows) send_cart_entry(c, row.id);
    check(c.market->settle_one() && c.world.purchase_plans.size() == 1, "first entry is planned before reopening");
    c.market->open(c.key_of(c.buyer), c.buyer, other_market ? c.node + 1000000 : c.node, other_market ? c.actor + 1000000 : c.actor);
    c.world.sent.clear();
    c.settle_all();
    check(cart_replies(c, MarketplaceResponse::Success) == (other_market ? 1u : 3u), "reopening preserves the planned first write and same-manager cart");
    if (other_market)
        for (size_t i = 1; i < rows.size(); ++i) check(cart_replies(c, MarketplaceResponse::NodeNotFound, rows[i].id) == 1, "pending old-market entries recheck the open market");
    check_cart_units(c, other_market ? 1 : 3, other_market ? 2 : 0, buyer_before, seller_before, "reopened cart");
    std::cout << "  [ok] shopping_list_reopen other_market=" << other_market << "\n";
}

void shopping_list_stale(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 20, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : rows) send_cart_entry(c, row.id);
    check(c.market->settle_one() && c.world.purchase_plans.size() == 1, "only first entry has planned");
    auto moved = *c.stored_bags(c.buyer);
    moved.backpack.emplace(9, scroll(id_of(0xf10000), 1));
    c.repository.save_from(moved, moved.revision);
    const auto fresh = *c.stored_bags(c.buyer);
    check(c.market->settle_one() && c.world.stores == 1, "first store observes Stale");
    check(c.world.purchase_plans.size() == 1 && !c.purchase_response() && c.sales() == 0, "next entry waits for the bags/purse resync");
    check(c.market->settle_one(), "resync completes before next prefetch");
    check(c.world.purchase_plans.size() == 1 && c.world.person(c.buyer).bags->revision == fresh.revision,
          "fresh bags are adopted before a later plan");
    c.settle_all();
    check(c.world.purchase_plans.size() == 3 && c.world.purchase_plans[1].second == fresh.revision &&
          c.world.purchase_plans[2].second > fresh.revision, "later entries plan from each preceding adopted revision");
    check(cart_replies(c, MarketplaceResponse::ErrorGeneric, rows[0].id) == 1 && cart_replies(c, MarketplaceResponse::Success) == 2,
          "stale first entry is refused and valid remainder succeeds");
    check(c.stored_bags(c.buyer)->backpack.at(9) == fresh.backpack.at(9), "resync preserves the intervening pickup");
    check_cart_units(c, 2, 1, buyer_before, seller_before, "stale cart");
    std::cout << "  [ok] shopping_list_stale\n";
}

void shopping_list_stopped(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 21, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    c.world.sent.clear();
    for (const auto& row : rows) send_cart_entry(c, row.id);
    c.market->stop_reads();
    check(c.world.stores == 0 && c.world.purchase_plans.empty(), "stopped cart has no plan or store");
    for (const auto& row : rows) check(cart_replies(c, MarketplaceResponse::ServiceMaintenance, row.id) == 1, "each stopped entry is refused once");
    check_cart_units(c, 0, 3, buyer_before, seller_before, "stopped cart");
    std::cout << "  [ok] shopping_list_stopped\n";
}

void shopping_list_bound(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 22, cart_settings());
    const auto rows = seed_cart(c);
    const auto buyer_before = c.stored_purse(c.buyer), seller_before = c.stored_purse(c.seller);
    // Each character's own limit of waiting lines (the user's decision of 2026-11-12), not one bound for everybody: the buyer and the
    // seller (here a second shopper) fill theirs side by side and each is refused only at its own 64.
    const size_t bound = Marketplace::kMaxQueuedPurchases;
    c.world.sent.clear();
    send_cart_entry(c, rows[0].id);
    send_cart_entry(c, id_of(0xfd0000), c.seller);  // another character has its own active prefetch
    for (size_t i = 0; i < bound; ++i) {
        send_cart_entry(c, id_of(0xfe0000 + i));
        send_cart_entry(c, id_of(0xfc0000 + i), c.seller);
    }
    check(cart_replies(c, MarketplaceResponse::ServiceMaintenance) == 0 && c.world.stores == 0,
          "each character's limit of waiting lines is accepted without executing jobs");
    const auto overflow = id_of(0xff0000), overflow_seller = id_of(0xfb0000);
    send_cart_entry(c, overflow);
    send_cart_entry(c, overflow_seller, c.seller);
    check(cart_replies(c, MarketplaceResponse::ServiceMaintenance, overflow) == 1 &&
              cart_replies(c, MarketplaceResponse::ServiceMaintenance, overflow_seller) == 1,
          "the next line of each character is refused at its own limit");
    c.market->stop_reads();
    check(cart_replies(c, MarketplaceResponse::ServiceMaintenance) == 2 * bound + 4 && c.world.stores == 0,
          "stop refuses both active prefetches and all bounded pending lines, once each, beside the two refused at the limit");
    check_cart_units(c, 0, 3, buyer_before, seller_before, "bounded cart");
    std::cout << "  [ok] shopping_list_bound\n";
}

void bag_save_races_store_job(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 1);
    const int64_t purse_before = c.stored_purse(c.seller);
    c.post_listing(c.stack_id(), 5);
    check(c.market->settle_one(), "the prefetch ran");
    check(c.world.stores == 0 && !c.registration_response(), "the store job is queued, nothing is answered yet (stores " + std::to_string(c.world.stores.load()) + ", response " + (c.registration_response() ? std::to_string(static_cast<int>(*c.registration_response())) : std::string("none")) + ")");
    // The game saves the seller's bags (a pickup) between the plan and the store job.
    auto moved = *c.stored_bags(c.seller);
    moved.backpack.emplace(5, scroll(id_of(0x777), 1));
    c.repository.save_from(moved, moved.revision);
    const auto after_game_save = *c.stored_bags(c.seller);
    check(c.market->settle_one(), "the store job ran");
    check(c.world.stores == 1, "the store job was run once");
    check(!c.registration_response(), "Stale: no early answer, the re-read is still to come");
    check(c.listings() == 0 && c.stored_purse(c.seller) == purse_before && c.stored_bags(c.seller)->backpack == after_game_save.backpack,
          "Stale stores nothing: no listing, the purse and the bags as the game saved them");
    // The mark holds through the re-read: a second write of the character is refused with 3.
    c.world.sent.clear();
    c.post_listing(c.stack_id(), 5);
    check(c.registration_response() == MarketplaceResponse::RequestAlreadyInProgress, "a second write during the re-read answers 3");
    check(c.market->settle_one(), "the re-read ran");
    check(c.registration_response() == MarketplaceResponse::ErrorGeneric, "Stale is answered ERROR_GENERIC once the re-read is adopted");
    c.memory_equals_store(c.seller, "after Stale");
    check(c.world.person(c.seller).bags->backpack.count(5) == 1, "memory holds the game's pickup");
    // The mark is gone: the next write is accepted and succeeds on the bags just read.
    c.post_listing(c.stack_id(), 5);
    c.settle_all();
    check(c.registration_response() == MarketplaceResponse::Success && c.listings() == 1, "the next write is accepted and stored");
    c.memory_equals_store(c.seller, "after the next write");
    std::cout << "  [ok] bag_save_races_store_job\n";
}

void commit_before_adopt_then_vendor_sale(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 2);
    const int64_t total = c.scrolls_of_seller();
    const auto stale = *c.world.person(c.seller).bags;  // the cache before the listing
    bool refused = false;
    // On the worker, after the commit and before the continuation adopts: the game thread sells the whole stack to a vendor from the cache.
    c.world.after_store = [&] {
        auto sold = stale;
        sold.backpack.clear();
        try {
            c.repository.save_from(sold, stale.revision);
        } catch (const pg::DatabaseError& error) {
            refused = error.is(pg::kStaleRevision);
        } catch (const std::exception& error) {
            std::cerr << "the vendor sale threw " << error.what() << "\n";
        }
    };
    c.post_listing(c.stack_id(), 5);
    c.settle_all();
    c.world.after_store = nullptr;
    check(c.registration_response() == MarketplaceResponse::Success, "the listing commits and is answered");
    check(refused, "the sale from the stale cache was refused by the revision (AR002)");
    check(c.scrolls_of_seller() == total, "the item exists once: the same count is in the bags and the escrow as before");
    check(c.listings() == 1 && scalar(db, "select coalesce(sum(quantity), 0) from node.marketplace_listings where node_guid = " +
                                              std::to_string(c.node)) == 5,
          "the escrow holds 5");
    c.memory_equals_store(c.seller, "after the adoption");
    int64_t held_after = 0;
    for (const auto& [slot, item] : c.world.person(c.seller).bags->backpack) held_after += item.quantity;
    check(held_after == total - 5, "a vendor sale from the adopted cache finds only the 15 left in the bags, not the escrowed 5");
    std::cout << "  [ok] commit_before_adopt_then_vendor_sale\n";
}

void logout_in_flight(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 3);
    const int64_t before = c.stored_purse(c.seller);
    const std::string old_key = c.key_of(c.seller);
    c.post_listing(c.stack_id(), 5);
    check(c.market->settle_one(), "the prefetch ran");
    c.world.logout(c.seller);
    c.market->forget(old_key);
    c.world.sent.clear();
    c.settle_all();
    check(c.listings() == 1, "the listing was stored");
    const int64_t fee = -c.world.last_delta;
    check(fee > 0 && c.stored_purse(c.seller) == before - fee, "the purse was debited once, by the fee");
    check(!c.registration_response(), "a connection that left is not answered");
    c.world.login(c.seller, "Seller");  // the relog reads the store
    c.memory_equals_store(c.seller, "after the relog");
    check(c.world.person(c.seller).bags->backpack.at(0).quantity == 15, "the relog sees the stack without the 5 in escrow");
    c.open(c.seller);
    c.post_listing(c.stack_id(), 3);
    c.settle_all();
    check(c.registration_response() == MarketplaceResponse::Success && c.listings() == 2, "the mark was released: the next write goes through");
    std::cout << "  [ok] logout_in_flight\n";
}

void relog_in_flight(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 4);
    const std::string old_key = c.key_of(c.seller);
    c.post_listing(c.stack_id(), 5);
    check(c.market->settle_one(), "the prefetch ran");
    c.world.logout(c.seller);
    c.market->forget(old_key);
    c.world.login(c.seller, "Seller");  // before the commit: the new connection reads the old bags and purse
    const int resent = c.world.person(c.seller).resent;
    c.open(c.seller, false);
    c.settle_all();
    check(c.listings() == 1, "the listing was stored");
    check(c.world.person(c.seller).resent > resent, "the new connection's containers are sent again");
    c.memory_equals_store(c.seller, "after the commit");
    check(!c.registration_response() && !c.purchase_response(), "the old connection is not answered, the new one asked nothing");
    check(c.world.person(c.seller).bags->backpack.at(0).quantity == 15, "the new connection holds the stack without the escrow");
    std::cout << "  [ok] relog_in_flight\n";
}

void relog_second_write(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 5);
    const std::string listing = c.list_now(5);
    const int64_t before = c.stored_purse(c.buyer);
    const std::string old_key = c.key_of(c.buyer);
    c.post_purchase(c.buyer, listing, 1);
    check(c.market->settle_one(), "the prefetch ran");
    c.world.logout(c.buyer);
    c.market->forget(old_key);
    c.world.login(c.buyer, "Buyer");
    c.open(c.buyer, false);
    c.post_purchase(c.buyer, listing, 1);  // the new connection asks again while the first is in flight
    check(c.purchase_response() == MarketplaceResponse::RequestAlreadyInProgress, "the second write answers 3");
    c.settle_all();
    check(c.sales() == 1, "exactly one sale was stored");
    check(scalar(db, "select quantity from node.marketplace_listings where id = '" + listing + "'") == 4, "one unit left the listing");
    check(c.stored_purse(c.buyer) == before - kPrice, "the buyer paid once");
    c.memory_equals_store(c.buyer, "after the sale");
    std::cout << "  [ok] relog_second_write\n";
}

void doubt_kills_connection(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 6);
    const std::string listing = c.list_now(5);
    const int64_t before = c.stored_purse(c.buyer);
    const auto bags_before = *c.stored_bags(c.buyer);
    db.session().exec("create constraint trigger slow_commit after insert on economy.marketplace_sales deferrable initially deferred"
                      " for each row execute function public.slow_commit()");
    c.post_purchase(c.buyer, listing, 1);
    check(c.market->settle_one(), "the prefetch ran");
    std::thread worker([&] { c.market->settle_one(); });  // the store job, with the COMMIT slowed
    const bool found = writer_when(db, "state = 'active' and query like 'COMMIT%'", true);
    worker.join();
    db.session().exec("drop trigger slow_commit on economy.marketplace_sales");
    check(found, "the writer's backend was found inside its COMMIT");
    check(!c.purchase_response(), "Doubt: no early answer, the re-read is still to come");
    // The reads of a Doubt: the seller's purse (the commit may have landed the pay; this purchase has no tax, so no treasury read), then
    // the buyer's bags and purse, whose continuation answers.
    check(c.market->settle_one(), "the seller's re-read ran");
    check(!c.purchase_response(), "the answer still waits for the buyer's re-read");
    check(c.market->settle_one(), "the buyer's re-read ran");
    check(c.purchase_response() == MarketplaceResponse::ErrorGeneric, "Doubt is answered ERROR_GENERIC after the re-read");
    check(c.world.person(c.seller).purse == c.stored_purse(c.seller), "the seller's purse in memory equals the stored one after Doubt");
    check(c.world.treasury == scalar(db, "select coalesce(max(copper), 0) from node_inventories where node_guid = " + std::to_string(c.node)),
          "the treasury in memory equals the stored one after Doubt");
    check(c.sales() == 0 && c.stored_purse(c.buyer) == before && c.stored_bags(c.buyer)->backpack == bags_before.backpack,
          "the killed transaction did not land");
    c.memory_equals_store(c.buyer, "after Doubt");
    c.post_purchase(c.buyer, listing, 1);
    c.settle_all();
    check(c.purchase_response() == MarketplaceResponse::Success && c.sales() == 1, "the mark was released: the next purchase goes through");
    c.memory_equals_store(c.buyer, "after the next purchase");
    std::cout << "  [ok] doubt_kills_connection\n";
}

void stop_with_queued(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 7);
    const std::string listing = c.list_now(10);
    const int64_t buyer_before = c.stored_purse(c.buyer);
    db.session().exec("create constraint trigger slow_commit after insert on node.marketplace_listings deferrable initially deferred"
                      " for each row execute function public.slow_commit()");
    c.market->start_reads();
    c.post_listing(c.stack_id(), 3);  // the running write: its COMMIT is slow
    bool running = false;
    for (int attempt = 0; attempt < 200 && !running; ++attempt) {
        c.market->tick();  // drains the continuation of the prefetch, which posts the store job
        running = writer_when(db, "state = 'active' and query like 'COMMIT%'", false);
        if (!running) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    check(running, "the store job is inside its COMMIT");
    c.post_purchase(c.buyer, listing, 1);  // queued behind it
    c.market->stop_reads();
    db.session().exec("drop trigger slow_commit on node.marketplace_listings");
    check(c.registration_response() == MarketplaceResponse::Success, "the running job committed and was answered");
    check(c.purchase_response() == MarketplaceResponse::ServiceMaintenance, "the queued job answered 17");
    check(c.listings() == 2 && c.sales() == 0 && c.stored_purse(c.buyer) == buyer_before, "the queued job stored nothing");
    std::cout << "  [ok] stop_with_queued\n";
}

void queue_full_801(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 8);
    const std::string listing = c.list_now(5);
    const int64_t before = c.stored_purse(c.buyer);
    // Fake people fill the worker's queue with prefetches until one of their purchases is refused at the post.
    const std::string missing = id_of(0xdead);
    bool full = false;
    for (int i = 0; i < 700 && !full; ++i) {
        const std::string key = "fake-" + std::to_string(i), id = id_of(0x900000 + i);
        c.world.add_fake(key, id);
        c.market->open(key, id, c.node, c.actor);
        c.world.sent.clear();
        c.post_purchase(id, missing, 1);
        full = c.purchase_response() == MarketplaceResponse::ServiceMaintenance;
    }
    check(full, "the queue filled up: a purchase was refused at the post");
    c.post_purchase(c.buyer, listing, 1);
    check(c.purchase_response() == MarketplaceResponse::ServiceMaintenance, "the buyer's purchase finding the queue full answers 17 at once");
    c.settle_all();
    check(c.sales() == 0 && c.stored_purse(c.buyer) == before, "no job was posted for it: nothing was stored");
    c.post_purchase(c.buyer, listing, 1);  // the mark was released with the refusal
    c.settle_all();
    check(c.purchase_response() == MarketplaceResponse::Success && c.sales() == 1, "the next purchase is accepted");
    std::cout << "  [ok] queue_full_801\n";
}

void row_lock_timeout(const std::string& url, pg::Database& db, const DesignCatalogs& catalogs) {
    Case c(url, db, catalogs, 9);
    const std::string listing = c.list_now(5);
    const int64_t before = c.stored_purse(c.buyer);
    const auto bags_in_memory = c.world.person(c.buyer).bags;
    const int64_t purse_in_memory = c.world.person(c.buyer).purse;
    c.world.statement_timeout = std::chrono::milliseconds(300);
    c.post_purchase(c.buyer, listing, 1);
    check(c.market->settle_one(), "the prefetch ran");
    {
        pg::Database holder(url);
        auto session = holder.session();
        pg::Transaction lock(session);
        session.exec("select 1 from node.marketplace_listings where id = $1 for update", {listing});
        check(c.market->settle_one(), "the store job ran against the held row lock");
    }
    check(c.purchase_response() == MarketplaceResponse::ServiceMaintenance, "57014 is answered 17");
    check(c.sales() == 0 && c.stored_purse(c.buyer) == before, "nothing was stored");
    check(c.world.person(c.buyer).purse == purse_in_memory && c.world.person(c.buyer).bags == bags_in_memory, "memory is unchanged");
    c.world.statement_timeout = std::chrono::milliseconds(5000);
    c.post_purchase(c.buyer, listing, 1);
    c.settle_all();
    check(c.purchase_response() == MarketplaceResponse::Success && c.sales() == 1, "the next write is accepted");
    c.memory_equals_store(c.buyer, "after the next write");
    std::cout << "  [ok] row_lock_timeout\n";
}

// ---- the call site ----

std::string squash(std::string text) {
    std::string out;
    for (const char c : text)
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') out += c;
    return out;
}

size_t count_of(const std::string& text, const std::string& needle) {
    size_t n = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++n;
    return n;
}

void call_site_pins() {
    std::ifstream in(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/marketplace.inl");
    std::ifstream in2(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/marketplace.cpp");
    std::stringstream text;
    text << in.rdbuf() << "\n" << in2.rdbuf();
    const std::string source = text.str();
    check(!source.empty(), "marketplace.inl is where the pin looks");
    check(source.find("store_with_money") == std::string::npos, "pin: marketplace.inl has no store_with_money");
    for (const char* gone : {"marketplace_store_listing", "marketplace_store_purchase", "marketplace_store_removal", "marketplace_failure",
                             "marketplace_heal", "inventory_repository()"})
        check(source.find(gone) == std::string::npos, std::string("pin: marketplace.inl has no ") + gone);
    // The one store call is the relay's worker-side override: the game thread's code (the plan, the adoption) never runs a write.
    check(count_of(squash(source), "run_marketplace_write(") == 1, "pin: run_marketplace_write is called once, from the relay's store()");
    const auto relay_store = squash(source).find("MarketplaceWriteResultGameServer::MarketplaceRelay::store(constaoc::marketplace::MarketplaceWriteJob&job){returnaoc::marketplace::"
                                                 "run_marketplace_write(");
    check(relay_store != std::string::npos, "pin: that call is the body of MarketplaceRelay::store");
    check(squash(source).find("mail_->delivered(listing.seller)") == std::string::npos,
          "pin: the seller's pip takes the count the job read (no read on the game thread)");
}

}  // namespace

int main() {
    try {
        call_site_pins();
    } catch (const std::exception& error) {
        std::cerr << "test_marketplace_async_writes: FAILED: " << error.what() << "\n";
        return 1;
    }
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_async_writes: the call-site pins passed; the scenarios are skipped (set AOC_DATABASE_URL to run them)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_async_writes");
        pg::Database database(owned.url());
        pg::apply_schema(database);
        database.session().exec("create function public.slow_commit() returns trigger language plpgsql as $$ begin perform pg_sleep(2); return null; end $$");
        const auto catalogs = DesignCatalogs::load(std::filesystem::path(AOC_REPO_ROOT) / "design");
        shopping_list(owned.url(), database, catalogs, 11, false);
        shopping_list(owned.url(), database, catalogs, 12, true);
        shopping_list_duplicates(owned.url(), database, catalogs);
        shopping_list_budget(owned.url(), database, catalogs, true);
        shopping_list_budget(owned.url(), database, catalogs, false);
        shopping_list_gone_first(owned.url(), database, catalogs);
        shopping_list_relog(owned.url(), database, catalogs);
        shopping_list_reopen(owned.url(), database, catalogs, false);
        shopping_list_reopen(owned.url(), database, catalogs, true);
        shopping_list_stale(owned.url(), database, catalogs);
        shopping_list_stopped(owned.url(), database, catalogs);
        shopping_list_bound(owned.url(), database, catalogs);
        bag_save_races_store_job(owned.url(), database, catalogs);
        commit_before_adopt_then_vendor_sale(owned.url(), database, catalogs);
        logout_in_flight(owned.url(), database, catalogs);
        relog_in_flight(owned.url(), database, catalogs);
        relog_second_write(owned.url(), database, catalogs);
        doubt_kills_connection(owned.url(), database, catalogs);
        stop_with_queued(owned.url(), database, catalogs);
        queue_full_801(owned.url(), database, catalogs);
        row_lock_timeout(owned.url(), database, catalogs);
    } catch (const std::exception& error) {
        std::cerr << "test_marketplace_async_writes: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_marketplace_async_writes: all checks passed\n";
    return 0;
}
