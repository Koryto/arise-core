// MarketplacePlan and MarketplaceAdoption (features/marketplace/net/marketplace_plan.h, marketplace_adoption.h): the game thread's two halves
// of a stored step of the market (docs/marketplace.md "Storage").
//
// The plan: a listing, a purchase and a removal each become a MarketplaceWriteJob from the bags the server holds in memory, with grant_all over a
// StagingInventoryRepository on a PinnedBags -- no repository, no database. NoRoom answers at once; bags that are not in memory fail the plan.
// The call site is pinned by reading GameServer's marketplace.inl (AOC_REPO_ROOT, as test_class_pass_pins does): the plan functions reach the cache
// and nothing that reads the database.
//
// The adoption: a character is found by id (a logout in flight adopts nothing; a relog in flight puts the stored bags in the cache and sends the new
// connection its containers again); a purse takes the job's absolute value only while its generation is the one the plan stamped, else a read of the
// stored balance is asked for, at most three times, and a read that still finds the purse moved leaves memory alone. The DB-ordered cases (memory
// equals the database whichever writer commits first) are test_marketplace_adoption_db. Needs no database.
#include "features/marketplace/net/marketplace_adoption.h"
#include "features/marketplace/net/marketplace_plan.h"

#include "items/design_catalogs.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::marketplace;
using namespace aoc::items;
using aoc::storage::pg::MarketplaceListingRow;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr uint64_t kScroll = 0x5429e887847b04d1ULL;       // Consumable_Commission_Scroll_GatheringXP_T1: a plain item, 20 to a stack
constexpr uint64_t kCertificate = 0x5429e8fe502c0006ULL;  // one to a stack, no resource: fills a cell
constexpr int64_t kNode = 0x62d024b45678LL;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string guid(char prefix, uint64_t n) {
    std::ostringstream out;
    out << prefix << std::hex << std::setfill('0') << std::setw(31) << n;
    return out.str();
}

ItemInstance item(const std::string& id, uint64_t record, uint32_t quantity) {
    ItemInstance out;
    out.id = id;
    out.variant = ItemVariant{record, 0};
    out.creation = ItemCreationState{1, 0.0f, 639053093010000000ULL};
    out.quantity = quantity;
    return out;
}

InventorySnapshot bags_of(const std::string& owner, uint64_t revision, uint32_t capacity) {
    InventorySnapshot row;
    row.owner_id = owner;
    row.class_name = "Bard";
    row.backpack_capacity = capacity;
    row.starting_equipment_granted = true;
    row.revision = revision;
    return row;
}

const std::string kSeller = "anna", kBuyer = "bert";

MarketplaceListingRow listing_of(const ItemInstance& held, uint32_t quantity) {
    MarketplaceListingRow row;
    row.id = guid('c', 1);
    row.node = kNode;
    row.seller = kSeller;
    row.seller_name = "Anna";
    row.item = held;
    row.item.quantity = quantity;
    row.item_name = "Scroll";
    row.price = 100;
    row.issued_at = 1'790'000'000.0;
    row.expires_at = row.issued_at + 259200.0;
    return row;
}

// ---- the plan ----

int new_ids = 0;
std::string next_id() { return guid('d', ++new_ids); }

void plan_cases(const DesignCatalogs& catalogs) {
    const auto bags_for = [&](std::optional<InventorySnapshot> cached) {
        return MarketplaceBags{catalogs, std::move(cached), "Bard", 4, &next_id, kCopper};
    };

    // PinnedBags: one owner, a copy; a load of another owner and any save throw.
    {
        PinnedBags pinned(kSeller, bags_of(kSeller, 5, 4));
        check(pinned.load(kSeller) && pinned.load(kSeller)->revision == 5, "the pinned owner's bags load");
        bool threw = false;
        try { (void)pinned.load(kBuyer); } catch (const std::logic_error&) { threw = true; }
        check(threw, "another owner's load throws: the plan has no database to ask");
        threw = false;
        try { pinned.save(bags_of(kSeller, 5, 4)); } catch (const std::logic_error&) { threw = true; }
        check(threw, "a save through the pinned bags throws");
    }

    // A listing: 3 of 5 scrolls leave the bags; the fee leaves the purse; the storefront and the listing are in the job. Nothing stored here.
    {
        auto seller = bags_of(kSeller, 5, 4);
        seller.backpack[0] = item(guid('a', 1), kScroll, 5);
        const auto escrowed = item(guid('a', 2), kScroll, 3);
        ListingStep step{kSeller, listing_of(escrowed, 3), guid('a', 1), 3, 50, "Anna's Storefront"};
        const auto plan = plan_listing(bags_for(seller), step);
        check(plan.status == MarketplacePlanStatus::Planned, "the listing plans: " + plan.what);
        check(plan.job.inventory && plan.job.inventory->loaded_revision == 5, "the staged bags are derived from revision 5");
        check(plan.job.reason && plan.job.reason->reason == aoc::storage::pg::ItemReason::MarketplaceList, "the ledger's reason");
        check(plan.job.character == kSeller && plan.job.currency == kCopper && plan.job.delta == -50, "the fee is a debit of the seller's copper");
        check(plan.job.delta_tag && plan.job.delta_tag->reason == aoc::storage::pg::MoneyReason::MarketplaceFee &&
                  plan.job.delta_tag->kind == aoc::storage::pg::PartyKind::System,
              "the fee's ledger row names nobody");
        check(plan.job.storefront && plan.job.storefront->description == "Anna's Storefront" && plan.job.insert && plan.job.insert->id == guid('c', 1),
              "the storefront and the listing");
        check(plan.before.backpack.at(0).quantity == 5 && plan.after.backpack.at(0).quantity == 2, "5 scrolls become 2 in the bags");
        check(plan.job.inventory->snapshot.backpack.at(0).quantity == 2, "the job stores the bags as they become");
    }

    // A purchase: the buyer pays subtotal + tax, gets the granted item, the listing's quantity is taken; the seller by purse, by mail or owed.
    {
        const auto granted = item(guid('b', 1), kScroll, 2);
        PurchaseStep step;
        step.buyer = kBuyer;
        step.listing = listing_of(item(guid('a', 2), kScroll, 3), 3);
        step.quantity = 2;
        step.subtotal = 200;
        step.tax = 10;
        step.granted = granted;
        step.credited = 10;
        step.now = 1'790'000'100.0;
        step.pay_now = true;
        auto buyer = bags_of(kBuyer, 9, 4);
        const auto plan = plan_purchase(bags_for(buyer), step);
        check(plan.status == MarketplacePlanStatus::Planned, "the purchase plans: " + plan.what);
        check(plan.job.inventory->loaded_revision == 9 && plan.job.reason && plan.job.reason->reason == aoc::storage::pg::ItemReason::MarketplaceBuy, "the buyer's bags at revision 9");
        check(plan.job.delta == -210 && plan.job.character == kBuyer, "the buyer pays subtotal + tax");
        check(plan.job.delta_tag && plan.job.delta_tag->reason == aoc::storage::pg::MoneyReason::MarketplaceBuy &&
                  plan.job.delta_tag->kind == aoc::storage::pg::PartyKind::Character && plan.job.delta_tag->party == kSeller,
              "the buyer's ledger row names the seller");
        check(plan.job.take && plan.job.take->quantity == 2 && plan.job.take->listing == guid('c', 1), "the listing's quantity is taken by its guard");
        check(plan.job.seller == kSeller && plan.job.pay_seller == 200 && plan.job.credited == 10 && plan.job.node == kNode,
              "the seller is paid in the purse, the treasury credited");
        check(plan.job.sale && plan.job.sale->paid && plan.job.sale->paid_by == 1 && !plan.job.mail, "the sale row says purse, no mail");
        check(plan.after.backpack.at(0).quantity == 2, "the buyer holds the 2");

        step.pay_now = false;
        step.by_mail = true;
        aoc::storage::pg::MailRow sold;
        sold.character = kSeller;
        step.sold = sold;
        const auto mailed = plan_purchase(bags_for(buyer), step);
        check(mailed.job.mail && mailed.job.pay_seller == 0 && mailed.job.seller.empty() && mailed.job.sale->paid_by == 2, "by mail: the mail, no purse pay, paid_by 2");

        step.by_mail = false;
        step.sold.reset();
        const auto owed = plan_purchase(bags_for(buyer), step);
        check(!owed.job.mail && owed.job.pay_seller == 0 && !owed.job.sale->paid && owed.job.sale->paid_by == 1, "owed: no mail, no pay, not paid");
    }

    // NoRoom answers at the plan: nothing for the worker.
    {
        auto buyer = bags_of(kBuyer, 9, 1);
        buyer.backpack[0] = item(guid('b', 7), kCertificate, 1);
        PurchaseStep step;
        step.buyer = kBuyer;
        step.listing = listing_of(item(guid('a', 2), kScroll, 3), 3);
        step.quantity = 2;
        step.subtotal = 200;
        step.granted = item(guid('b', 1), kScroll, 2);
        const auto plan = plan_purchase(MarketplaceBags{catalogs, buyer, "Bard", 1, &next_id, kCopper}, step);
        check(plan.status == MarketplacePlanStatus::NoRoom && !plan.job.inventory, "a full bag is NoRoom and plans no store");
    }

    // Bags not in memory fail the plan (nothing reads the database to find them); a take of a stack not held fails it too.
    {
        ListingStep step{kSeller, listing_of(item(guid('a', 2), kScroll, 3), 3), guid('a', 1), 3, 50, "x"};
        const auto absent = plan_listing(bags_for(std::nullopt), step);
        check(absent.status == MarketplacePlanStatus::Failed && !absent.what.empty() && !absent.job.inventory, "no cached bags: Failed, with a reason");
        auto seller = bags_of(kSeller, 5, 4);
        seller.backpack[0] = item(guid('a', 9), kScroll, 5);
        const auto not_held = plan_listing(bags_for(seller), step);
        check(not_held.status == MarketplacePlanStatus::Failed && !not_held.what.empty(), "a take of an instance not held: Failed");
    }

    // A removal: the listing's item comes back; no coin moves.
    {
        auto seller = bags_of(kSeller, 5, 4);
        RemovalStep step{kSeller, listing_of(item(guid('a', 2), kScroll, 3), 3), item(guid('a', 3), kScroll, 3)};
        const auto plan = plan_removal(bags_for(seller), step);
        check(plan.status == MarketplacePlanStatus::Planned && plan.job.reason && plan.job.reason->reason == aoc::storage::pg::ItemReason::MarketplaceRemove, "the removal plans: " + plan.what);
        check(plan.job.removal && plan.job.removal->quantity == 3 && plan.job.removal->seller == kSeller && plan.job.delta == 0, "the removal row, no coin");
        check(plan.after.backpack.at(0).quantity == 3, "the 3 are back in the bags");
    }

    // A description needs no bags.
    {
        const auto job = plan_description(kNode, kSeller, "Hello", 1'790'000'000.0);
        check(job.description && job.description->description == "Hello" && !job.inventory && job.delta == 0, "a description is only its row");
        check(job.description->issued_at == 1'790'000'000.0, "it carries the time a storefront made by it is issued at");
    }
}

// The plan functions of GameServer reach the cache and nothing that reads the database.
void call_site_pins() {
    std::ifstream in(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/marketplace.inl");
    std::ifstream in2(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/marketplace.cpp");
    std::stringstream text;
    text << in.rdbuf() << "\n" << in2.rdbuf();
    const std::string source = text.str();
    const auto from = source.find("aoc::marketplace::MarketplaceBags GameServer::marketplace_bags(");
    const auto to = source.find("ClientState* GameServer::marketplace_client_of(");
    check(from != std::string::npos && to != std::string::npos && from < to, "the plan functions are where the pin looks");
    const std::string plans = source.substr(from, to - from);
    check(plans.find("postgres_inventory().cache().get(") != std::string::npos, "the plan reads the bags from the inventory cache");
    for (const char* forbidden : {"inventory_repository()", ".load(", "load_stored", "require_database", "account_of", "resync(", "database_", "session()"})
        check(plans.find(forbidden) == std::string::npos, std::string("the plan functions must not contain ") + forbidden);
    // account_of_character reads the database for a seller who is not online: only the worker's prefetch reads it, the game thread is handed it.
    const auto probation = source.find("bool GameServer::MarketplaceRelay::seller_on_probation(");
    check(probation != std::string::npos, "seller_on_probation is in the relay");
    const auto probation_end = source.find("std::optional<aoc::net::MarketplaceCharacter> GameServer::MarketplaceRelay::character(", probation);
    check(source.substr(probation, probation_end - probation).find("account_of") == std::string::npos,
          "seller_on_probation (game thread) does not read an account from the database");
    // The newer cache wins: a commit whose bags the cache refused (BagsFate::Newer) does not reach the worn stats.
    const auto adopt_from = source.find("GameServer::marketplace_adopt_listing(const");
    const auto adopt_to = source.find("GameServer::marketplace_adopt_wallet_read(const", adopt_from);
    check(adopt_from != std::string::npos && adopt_to != std::string::npos, "the three adoptions are where the pin looks");
    const std::string adoptions = source.substr(adopt_from, adopt_to - adopt_from);
    size_t applies = 0;
    for (auto at = adoptions.find("CharacterEquipmentSync{"); at != std::string::npos; at = adoptions.find("CharacterEquipmentSync{", at + 1), ++applies)
        check(adoptions.substr(at > 220 ? at - 220 : 0, at > 220 ? 220 : at).find("Newer") != std::string::npos,
              "an equipment sync of a commit's bags is behind a BagsFate::Newer check");
    check(applies == 3, "the listing, the purchase and the removal each sync the worn stats");
    // The seller's pip goes through the mail generation (adopt_unread), never straight from the worker's older count.
    check(adoptions.find("mail_->delivered(") == std::string::npos && adoptions.find("adopt_unread(listing.seller, plan.stamps.seller_mail") != std::string::npos,
          "the purchase announces the seller's pip through adopt_unread, stamped when the job was posted");
}

// ---- the adoption ----

struct FakeEdges final : IMarketplaceAdoptionEdges {
    std::map<std::string, std::string> connections;  // character -> client key
    std::map<std::string, uint64_t> purse_generations;
    std::map<std::string, int64_t> purses;
    std::map<int64_t, uint64_t> treasury_generations;
    std::map<int64_t, int64_t> treasuries;
    std::vector<InventorySnapshot> put;
    std::map<std::string, uint64_t> cache_revisions;  // the inventory cache's entry per character
    std::vector<std::string> resent;
    std::map<std::string, uint64_t> mail_generations;  // Mail::generation per character; absent = no mail service
    std::vector<std::pair<std::string, int32_t>> announced;
    uint64_t clock = 100;

    std::optional<std::string> connection_of(const std::string& character) const override {
        const auto it = connections.find(character);
        return it == connections.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    std::optional<uint64_t> bags_revision(const std::string& character) const override {
        const auto it = cache_revisions.find(character);
        return it == cache_revisions.end() ? std::nullopt : std::optional<uint64_t>(it->second);
    }
    void put_bags(InventorySnapshot stored) override { put.push_back(std::move(stored)); }
    std::optional<uint64_t> mail_generation(const std::string& character) const override {
        const auto it = mail_generations.find(character);
        return it == mail_generations.end() ? std::nullopt : std::optional<uint64_t>(it->second);
    }
    void announce_unread(const std::string& character, int32_t unread) override { announced.emplace_back(character, unread); }
    void resend_containers(const std::string& key) override { resent.push_back(key); }
    std::optional<uint64_t> purse_generation(const std::string& character) const override {
        const auto it = purse_generations.find(character);
        return it == purse_generations.end() ? std::nullopt : std::optional<uint64_t>(it->second);
    }
    void adopt_purse(const std::string& character, uint64_t, int64_t stored) override {
        purses[character] = stored;
        purse_generations[character] = ++clock;
    }
    uint64_t treasury_generation(int64_t node) const override {
        const auto it = treasury_generations.find(node);
        return it == treasury_generations.end() ? 0 : it->second;
    }
    void adopt_treasury(int64_t node, int64_t stored) override {
        treasuries[node] = stored;
        treasury_generations[node] = ++clock;
    }
};

void adoption_cases() {
    // logout_in_flight: the character is gone; nothing is put, nothing sent, no purse written.
    {
        FakeEdges edges;
        MarketplaceAdoption adoption(edges);
        check(adoption.adopt_bags(kBuyer, "k1", bags_of(kBuyer, 12, 4)) == BagsFate::Absent, "a character that left: Absent");
        check(edges.put.empty() && edges.resent.empty(), "an absent character's cache and connection are left alone");
        const auto purse = adoption.adopt_purse(kBuyer, kCopper, 7, 900);
        check(!purse.applied && !purse.reread && edges.purses.empty(), "an absent character's purse is not written and not read");
    }
    // The same connection: the cache takes the stored bags at their revision; nothing is re-sent.
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k1";
        MarketplaceAdoption adoption(edges);
        check(adoption.adopt_bags(kBuyer, "k1", bags_of(kBuyer, 12, 4)) == BagsFate::Adopted, "the planned connection: Adopted");
        check(edges.put.size() == 1 && edges.put[0].revision == 12 && edges.resent.empty(), "the cache is at revision 12, no containers re-sent");
    }
    // relog_in_flight: the character is on another connection than the plan's: the cache is at the new revision and the containers go out again.
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k2";
        MarketplaceAdoption adoption(edges);
        check(adoption.adopt_bags(kBuyer, "k1", bags_of(kBuyer, 12, 4)) == BagsFate::Relogged, "another connection: Relogged");
        check(edges.put.size() == 1 && edges.put[0].revision == 12, "the cache takes the stored bags at revision 12");
        check(edges.resent == std::vector<std::string>{"k2"}, "the NEW connection's containers are sent again");
    }
    // The cache already holds a NEWER revision (another writer committed after this step): the older bags are not put but the containers are sent again (the callers skip the storage events),
    // and the fate tells the caller not to apply them to the worn stats or the storage events (marketplace.inl, the newer cache wins).
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k2";
        edges.cache_revisions[kBuyer] = 20;
        MarketplaceAdoption adoption(edges);
        check(adoption.adopt_bags(kBuyer, "k1", bags_of(kBuyer, 12, 4)) == BagsFate::Newer, "a newer cache: Newer");
        check(edges.put.empty(), "the older bags are not put");
        check(edges.resent == std::vector<std::string>{"k2"}, "the connection's containers are sent again: the callers skip the storage events, so the client would stay stale");
        edges.connections[kBuyer] = "k1";
        edges.cache_revisions[kBuyer] = 12;
        check(adoption.adopt_bags(kBuyer, "k1", bags_of(kBuyer, 12, 4)) == BagsFate::Adopted, "the same revision is the commit's own: Adopted");
    }
    // The seller's unread pip: the count a store job read on the worker is announced only while the mail generation is the one stamped
    // when the job was posted. A claim/read/delete the player made in between moved it: the older count is not announced, a fresh one is read.
    {
        FakeEdges edges;
        edges.mail_generations[kBuyer] = 4;
        MarketplaceAdoption adoption(edges);
        const auto held = adoption.adopt_unread(kBuyer, 4, 3);
        check(held.applied && !held.reread && edges.announced.size() == 1 && edges.announced[0].second == 3, "an unmoved mail generation announces the job's count");
        edges.mail_generations[kBuyer] = 5;  // the seller claimed a mail meanwhile
        const auto moved = adoption.adopt_unread(kBuyer, 4, 3);
        check(!moved.applied && moved.reread && edges.announced.size() == 1, "a moved mail generation announces nothing");
        check(moved.reread->kind == MarketplaceReread::Kind::Unread && moved.reread->character == kBuyer && moved.reread->generation == 5 &&
                  moved.reread->attempt == 1, "and asks for a count read, stamped with the generation now");
        // The read comes back: the count the store holds now is announced while the generation holds ...
        const auto done = adoption.adopt_read(*moved.reread, 2);
        check(done.applied && edges.announced.size() == 2 && edges.announced[1].second == 2, "the fresh count is announced");
        // ... and asked again when it moved once more; no service or no stamp never announces the old count.
        edges.mail_generations[kBuyer] = 6;
        const auto again = adoption.adopt_read(*moved.reread, 2);
        check(!again.applied && again.reread && again.reread->attempt == 2 && edges.announced.size() == 2, "a generation that moved again: read again");
        check(!adoption.adopt_unread(kBuyer, std::nullopt, 3).applied && edges.announced.size() == 2, "no stamp: not announced as the old count");
        check(!adoption.adopt_unread(kSeller, 1, 3).applied && edges.announced.size() == 2, "no mail service: nothing");
    }
    // A purse whose generation holds takes the job's value; one that moved is not written and asks for a read stamped with the generation now.
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k1";
        edges.purse_generations[kBuyer] = 7;
        MarketplaceAdoption adoption(edges);
        const auto held = adoption.adopt_purse(kBuyer, kCopper, 7, 900);
        check(held.applied && !held.reread && edges.purses.at(kBuyer) == 900, "an unmoved purse takes the job's value");
        edges.purse_generations[kBuyer] = 50;  // another writer
        const auto moved = adoption.adopt_purse(kBuyer, kCopper, 7, 800);
        check(!moved.applied && moved.reread && edges.purses.at(kBuyer) == 900, "a moved purse keeps what memory has");
        check(moved.reread->generation == 50 && moved.reread->attempt == 1 && moved.reread->character == kBuyer, "the read is stamped with the generation now");
        const auto relogged = adoption.adopt_purse(kBuyer, kCopper, std::nullopt, 800);
        check(!relogged.applied && relogged.reread, "a purse that was not in the world at the plan is read, not written");
    }
    // The read's continuation: applies at the stamped generation; asks again when it moved; gives up after three reads and leaves memory alone.
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k1";
        edges.purse_generations[kBuyer] = 50;
        edges.purses[kBuyer] = 777;
        MarketplaceAdoption adoption(edges);
        MarketplaceReread read = *adoption.begin_purse_read(kBuyer, kCopper);
        check(read.generation == 50 && read.attempt == 1, "begin_purse_read stamps the generation");
        const auto done = adoption.adopt_read(read, 950);
        check(done.applied && !done.reread && edges.purses.at(kBuyer) == 950, "the read applies while the generation holds");

        read = *adoption.begin_purse_read(kBuyer, kCopper);
        int reads = 1;
        for (;; ++reads) {
            edges.purse_generations[kBuyer] += 1;  // another writer lands during every read
            const auto next = adoption.adopt_read(read, 1);
            check(!next.applied && edges.purses.at(kBuyer) == 950, "a read that finds the purse moved does not write it");
            if (!next.reread) break;
            check(next.reread->attempt == read.attempt + 1 && next.reread->generation == *edges.purse_generation(kBuyer), "the next read is re-stamped");
            read = *next.reread;
        }
        check(reads == MarketplaceAdoption::kRereads, "three reads, then memory is left alone");
    }
    // The treasury is the same rule on NodePlots::copper_generation.
    {
        FakeEdges edges;
        edges.treasury_generations[kNode] = 4;
        MarketplaceAdoption adoption(edges);
        check(adoption.adopt_treasury(kNode, 4, 30).applied && edges.treasuries.at(kNode) == 30, "an unmoved treasury takes the job's copper");
        edges.treasury_generations[kNode] = 99;
        const auto moved = adoption.adopt_treasury(kNode, 4, 40);
        check(!moved.applied && moved.reread && moved.reread->kind == MarketplaceReread::Kind::Treasury && moved.reread->generation == 99 &&
                  edges.treasuries.at(kNode) == 30,
              "a moved treasury is read, not written");
        check(adoption.adopt_read(*moved.reread, 55).applied && edges.treasuries.at(kNode) == 55, "the read applies at its generation");
    }
    // A resync (Stale / doubt): the worker's read of the bags and purse; the cache and the containers, the purse by its generation.
    {
        FakeEdges edges;
        edges.connections[kBuyer] = "k2";
        edges.purse_generations[kBuyer] = 5;
        MarketplaceAdoption adoption(edges);
        const auto stamp = *adoption.begin_purse_read(kBuyer, kCopper);
        const auto done = adoption.adopt_resync(kBuyer, bags_of(kBuyer, 20, 4), stamp, 321);
        check(done.applied && edges.purses.at(kBuyer) == 321 && edges.put.size() == 1 && edges.put[0].revision == 20 && edges.resent == std::vector<std::string>{"k2"},
              "the resync puts the stored bags, re-sends the containers and adopts the purse");
        FakeEdges gone;
        MarketplaceAdoption nobody(gone);
        check(!nobody.adopt_resync(kBuyer, bags_of(kBuyer, 20, 4), stamp, 321).applied && gone.put.empty() && gone.resent.empty(),
              "a resync for a character that left does nothing");
    }
}

}  // namespace

int main() {
    try {
        const auto catalogs = DesignCatalogs::load(std::filesystem::path(AOC_REPO_ROOT) / "design");
        plan_cases(catalogs);
        call_site_pins();
        adoption_cases();
    } catch (const std::exception& error) {
        std::cerr << "test_marketplace_plan: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_marketplace_plan: all checks passed\n";
    return 0;
}
