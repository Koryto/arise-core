#ifdef NDEBUG
#undef NDEBUG
#endif
// MarketplaceStore (features/marketplace/storage/marketplace_store.h, migration 110, docs/marketplace.md "Storage") against a real
// database: a listing and its storefront round-trip with every item column; a purchase's guarded take lowers the quantity, deletes the
// sold-out row and refuses -- changing nothing -- a listing that is gone, expired, of another node or holds less; eight racing buyers
// of one listing never pass its quantity; an escrowed instance that is also put in a warehouse fails 23505 at COMMIT (the registry);
// the sweep expires what is due, and two sweeps at once return each id once; a closed node's listings are read and taken back whatever their time and
// status (migration 200), a listing that is not there refused as Gone; a removal is the seller's own and at the quantity the
// caller returns; every write bumps the node's header version (migration 132), a partial take does not; a description makes its storefront when there is
// none and replaces the text when there is one; a sale row is paid or owed; and
// the schema applied again changes nothing.
//
// Skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "storage/postgres/schema.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace aoc::storage::pg;

namespace {

const std::string kSeller = "00000000000000000000000000000c01", kBuyer = "00000000000000000000000000000c02",
                  kOther = "00000000000000000000000000000c03";
constexpr int64_t kNode = 0x62d024b45678LL, kOtherNode = 0x62d025765679LL;
constexpr double kNow = 1'781'000'000.0 + 13'000'000.5;

std::string id_of(unsigned n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

MarketplaceListingRow listing(unsigned n, uint32_t quantity = 20, double issued = kNow) {
    MarketplaceListingRow out;
    out.id = id_of(0x1000 + n);
    out.node = kNode;
    out.seller = kSeller;
    out.seller_name = "Seller";
    out.item.id = id_of(0x2000 + n);
    out.item.variant = {0x63484c5856bcULL, 0};
    out.item.quantity = quantity;
    out.item.creation = aoc::items::ItemCreationState{7, 0.5f, 639057512277650000ULL};
    out.item.crate = aoc::items::CrateOrigin{"", 0x62d024b45678ULL};
    out.item.enchantment = 2;
    out.item_name = "Oak Wood";
    out.price = 100;
    out.issued_at = issued;
    out.expires_at = issued + 259200.0;
    out.status = 0;
    return out;
}

void in_transaction(Database& database, const std::function<void(Session&)>& run) {
    auto session = database.session();
    Transaction transaction(session);
    run(session);
    transaction.commit();
}

bool gone(Database& database, const std::function<void(Session&)>& run) {
    try {
        in_transaction(database, run);
    } catch (const MarketplaceRefused& refused) {
        return refused.reason() == MarketplaceRefused::Reason::Gone;
    }
    return false;
}

bool throws_with(const std::function<void()>& run, const char* sqlstate) {
    try {
        run();
    } catch (const DatabaseError& error) {
        return error.is(sqlstate);
    }
    return false;
}

int64_t scalar(Database& database, const std::string& sql) { return database.session().exec(sql).integer(0, 0); }

// Every listing the store holds, LISTED and EXPIRED, through the worker's read: all of them are due far enough ahead.
std::vector<MarketplaceListingRow> held(MarketplaceStore& store) { return store.due(1e18, 1000); }

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_store");
    Database database(owned.url());
    const auto version = apply_schema(database);
    assert(version >= 110);
    for (const auto* id : {&kSeller, &kBuyer, &kOther})
        database.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Fighter',10)",
                                {*id, *id == kSeller ? "Seller" : *id == kBuyer ? "Buyer" : "Other"});
    MarketplaceStore store(database);

    // A listing and its storefront round-trip, every item column included; the storefront is made once.
    in_transaction(database, [&](Session& s) {
        assert(MarketplaceStore::ensure_storefront(s, kNode, kSeller, "Seller's Storefront", kNow));
        assert(!MarketplaceStore::ensure_storefront(s, kNode, kSeller, "another", kNow + 1));
        MarketplaceStore::insert_listing(s, listing(1));
    });
    {
        const auto fronts = store.headers(kNode, kSeller, kNow).storefronts;
        const auto loaded = held(store);
        assert(fronts.size() == 1 && loaded.size() == 1);
        assert(fronts[0].description == "Seller's Storefront" && fronts[0].name == "Seller");
        assert(fronts[0].issued_at == kNow);
        assert(loaded[0] == listing(1));
        // One by id, as the service reads it back after a refused step.
        assert(store.listing(listing(1).id) == listing(1));
        assert(!store.listing(id_of(0xdead)));
    }
    assert(scalar(database, "select count(*) from item.instances where location = 'node.marketplace_listings'") == 1);
    std::cout << "  [ok] a listing and its storefront round-trip; the escrowed instance is registered\n";

    // The guarded take: part, then the rest (the row goes), and every refusal changes nothing.
    int32_t left = -1;
    in_transaction(database, [&](Session& s) { left = MarketplaceStore::take(s, listing(1).id, kNode, 5, kNow + 10); });
    assert(left == 15);
    assert(gone(database, [&](Session& s) { MarketplaceStore::take(s, listing(1).id, kNode, 16, kNow + 10); }));
    assert(gone(database, [&](Session& s) { MarketplaceStore::take(s, listing(1).id, kOtherNode, 1, kNow + 10); }));
    assert(gone(database, [&](Session& s) { MarketplaceStore::take(s, listing(1).id, kNode, 1, kNow + 259200.0); }));
    assert(gone(database, [&](Session& s) { MarketplaceStore::take(s, id_of(0xdead), kNode, 1, kNow); }));
    assert(held(store).at(0).item.quantity == 15);
    in_transaction(database, [&](Session& s) { left = MarketplaceStore::take(s, listing(1).id, kNode, 15, kNow + 10); });
    assert(left == 0 && held(store).empty());
    assert(scalar(database, "select count(*) from item.instances where location = 'node.marketplace_listings'") == 0);
    std::cout << "  [ok] the take lowers the quantity, deletes a sold-out row, refuses what is gone, expired, elsewhere or short\n";

    // A listing of one, bought out: the take that leaves 0 is stored (the check is `quantity >= 0`; `> 0` refused it with 23514
    // before the row could be deleted, so no 1-of-1 listing could ever be sold).
    in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, listing(6, 1)); });
    in_transaction(database, [&](Session& s) { left = MarketplaceStore::take(s, listing(6).id, kNode, 1, kNow + 10); });
    assert(left == 0 && held(store).empty());
    std::cout << "  [ok] a 1-of-1 listing is bought out and its row is gone\n";

    // Racing buyers. Any error other than the store's own refusal is counted, so a regression fails the assert, not the thread.
    auto race = [&](const std::string& id, const std::vector<int32_t>& takes, int& bought, int& refused, int& failed) {
        std::atomic<int> b{0}, r{0}, f{0};
        std::vector<std::thread> buyers;
        for (const auto n : takes)
            buyers.emplace_back([&, n] {
                Database own(owned.url());
                try {
                    in_transaction(own, [&](Session& s) { MarketplaceStore::take(s, id, kNode, n, kNow + 1); });
                    ++b;
                } catch (const MarketplaceRefused&) {
                    ++r;
                } catch (const std::exception&) {
                    ++f;
                }
            });
        for (auto& buyer : buyers) buyer.join();
        bought = b, refused = r, failed = f;
    };
    // Eight racing buyers of a listing of 5, one each: exactly 5 get it, the fifth taking the last.
    in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, listing(2, 5)); });
    {
        int bought = 0, refused = 0, failed = 0;
        race(listing(2).id, std::vector<int32_t>(8, 1), bought, refused, failed);
        assert(bought == 5 && refused == 3 && failed == 0 && held(store).empty());
    }
    // Two racing buyers of 2 and 3 of a listing of 5: both get theirs, whichever commits first (the second's WHERE is evaluated
    // again on the row the first left, 3 >= 3 or 2 >= 2).
    in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, listing(7, 5)); });
    {
        int bought = 0, refused = 0, failed = 0;
        race(listing(7).id, {2, 3}, bought, refused, failed);
        assert(bought == 2 && refused == 0 && failed == 0 && held(store).empty());
    }
    std::cout << "  [ok] racing buyers never pass the quantity, and the ones that fit all get theirs\n";

    // One place per instance: a listed instance also put in a warehouse fails at COMMIT, and nothing of it stays.
    assert(throws_with([&] {
        in_transaction(database, [&](Session& s) {
            MarketplaceStore::insert_listing(s, listing(3));
            s.exec("insert into item.warehouse_items (character_id, node_id, container_record, slot, instance_id, item_id, variation_id,"
                   " quantity) values ($1, 1, 1, 0, $2, 1, 0, 1)",
                   {kSeller, listing(3).item.id});
        });
    }, "23505"));
    assert(held(store).empty());
    std::cout << "  [ok] an escrowed instance cannot also sit in a warehouse (23505 at COMMIT)\n";

    // The sweep expires what is due, and only that; an expired listing is not for sale but is still the seller's to remove.
    in_transaction(database, [&](Session& s) {
        MarketplaceStore::insert_listing(s, listing(4, 3, kNow - 300000.0));
        MarketplaceStore::insert_listing(s, listing(5, 3, kNow));
    });
    {
        const auto expired = store.expire(kNow);
        assert(expired.size() == 1 && expired[0] == listing(4).id);
        assert(store.expire(kNow).empty());
        const auto loaded = held(store);
        assert(loaded.size() == 2);
        for (const auto& l : loaded) assert(l.status == (l.id == listing(4).id ? 3 : 0));
        assert(gone(database, [&](Session& s) { MarketplaceStore::take(s, listing(4).id, kNode, 1, kNow - 300000.0 + 1); }));
    }
    // The dev command's expiry: the seller's LISTED ones at this node, now.
    {
        const auto now_expired = store.expire_now(kSeller, kNode, kNow + 5);
        assert(now_expired.size() == 1 && now_expired[0].id == listing(5).id && now_expired[0].expires_at == kNow + 5);
        assert(store.expire_now(kSeller, kNode, kNow + 6).empty());
        for (const auto& l : held(store))
            if (l.id == listing(5).id) assert(l.status == 3 && l.expires_at == kNow + 5);  // what memory is told
    }
    // A removal is the seller's own, at this node.
    assert(gone(database, [&](Session& s) { MarketplaceStore::remove(s, listing(4).id, kNode, kOther, 3); }));
    assert(gone(database, [&](Session& s) { MarketplaceStore::remove(s, listing(4).id, kOtherNode, kSeller, 3); }));
    in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, listing(4).id, kNode, kSeller, 3); });
    in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, listing(5).id, kNode, kSeller, 3); });
    assert(held(store).empty());
    std::cout << "  [ok] the sweep and the dev expiry; a removal is the seller's own, expired or not\n";

    // A removal at a changed quantity is Gone: a buyer took 4 of 10 since the seller's process read the row, and handing back 10
    // would be 4 units from nowhere (without the guard the row is deleted at any quantity).
    in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, listing(24, 10)); });
    in_transaction(database, [&](Session& s) { MarketplaceStore::take(s, listing(24).id, kNode, 4, kNow + 10); });
    assert(gone(database, [&](Session& s) { MarketplaceStore::remove(s, listing(24).id, kNode, kSeller, 10); }));
    assert(store.listing(listing(24).id) && store.listing(listing(24).id)->item.quantity == 6);
    in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, listing(24).id, kNode, kSeller, 6); });
    assert(!store.listing(listing(24).id));
    std::cout << "  [ok] a removal at a changed quantity is Gone and changes nothing\n";

    // The header version: no row is 1; every insert, row delete, expiry and description change adds one; a partial take adds none.
    {
        auto at_other = [&](unsigned n, uint32_t quantity, double issued = kNow) {
            auto l = listing(n, quantity, issued);
            l.node = kOtherNode;
            return l;
        };
        auto version_now = [&] { return store.headers(kOtherNode, kSeller, kNow).version; };
        assert(version_now() == 1 && store.headers(kOtherNode, kSeller, kNow).storefronts.empty());
        in_transaction(database, [&](Session& s) {
            MarketplaceStore::ensure_storefront(s, kOtherNode, kSeller, "Other node", kNow);
            MarketplaceStore::insert_listing(s, at_other(30, 10));
        });
        assert(version_now() == 2);  // the first bump gives 2
        in_transaction(database, [&](Session& s) { MarketplaceStore::take(s, at_other(30, 10).id, kOtherNode, 3, kNow + 1); });
        assert(version_now() == 2);  // a partial take does not bump
        in_transaction(database, [&](Session& s) { MarketplaceStore::set_description(s, kOtherNode, kSeller, "New words", kNow + 1); });
        assert(version_now() == 3);
        in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, at_other(31, 4)); });
        assert(version_now() == 4);
        in_transaction(database, [&](Session& s) { MarketplaceStore::take(s, at_other(31, 4).id, kOtherNode, 4, kNow + 1); });
        assert(version_now() == 5);  // the take that sells out deletes the row
        assert(gone(database, [&](Session& s) { MarketplaceStore::remove(s, at_other(30, 10).id, kOtherNode, kSeller, 10); }));
        assert(version_now() == 5);  // a refused write bumps nothing (its transaction rolled back)
        in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, at_other(30, 10).id, kOtherNode, kSeller, 7); });
        assert(version_now() == 6);
        in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, at_other(32, 2, kNow - 300000.0)); });
        assert(version_now() == 7);
        assert(store.expire(kNow).size() == 1 && version_now() == 8);
        assert(store.expire(kNow).empty() && version_now() == 8);  // nothing due, nothing bumped
        in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, at_other(33, 2)); });
        assert(version_now() == 9);
        assert(store.expire_now(kSeller, kOtherNode, kNow + 5).size() == 1 && version_now() == 10);
        assert(store.expire_now(kSeller, kOtherNode, kNow + 6).empty() && version_now() == 10);
        in_transaction(database, [&](Session& s) { MarketplaceStore::take_expired(s, at_other(33, 2).id, kNow + 10); });
        assert(version_now() == 11);
        assert(store.headers(kNode, kSeller, kNow).version != 11);  // the other node keeps its own count

        // The reads: the requester's own storefront even with nothing listed; the rows by seller, live and due; the cap count.
        const auto header = store.headers(kOtherNode, kSeller, kNow);
        assert(header.storefronts.size() == 1 && header.storefronts[0].description == "New words" && header.storefronts[0].name == "Seller");
        assert(store.headers(kOtherNode, kBuyer, kNow).storefronts.empty());
        in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, at_other(32, 2).id, kOtherNode, kSeller, 2); });
        in_transaction(database, [&](Session& s) {
            MarketplaceStore::insert_listing(s, at_other(34, 5, kNow - 300000.0));
            MarketplaceStore::insert_listing(s, at_other(35, 5));
        });
        assert(store.headers(kOtherNode, kBuyer, kNow).storefronts.size() == 1);  // a LISTED listing shows the storefront
        assert(store.count(kOtherNode, kSeller) == 2 && store.count(kOtherNode, kBuyer) == 0);
        assert(store.listings(kOtherNode, kSeller).size() == 2 && store.listings(kOtherNode, kBuyer).empty());
        const auto live = store.live(kOtherNode, kNow);
        assert(live.size() == 1 && live[0] == at_other(35, 5));
        const auto due = store.due(kNow, 10);
        assert(due.size() == 1 && due[0].id == at_other(34, 5).id && store.due(kNow, 0).empty());
        for (const auto n : {34u, 35u})
            in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, at_other(n, 5).id, kOtherNode, kSeller, 5); });
    }
    std::cout << "  [ok] the header version: no row is 1, every write adds one, a partial take and a refused write add none; the reads\n";

    // Two sweeps at once return each due id once between them (skip locked), and every one of them is expired.
    {
        constexpr unsigned kDue = 12;
        in_transaction(database, [&](Session& s) {
            for (unsigned n = 0; n < kDue; ++n) MarketplaceStore::insert_listing(s, listing(40 + n, 3, kNow - 300000.0));
        });
        std::atomic<bool> go{false};
        std::vector<std::string> first, second;
        std::atomic<int> failed{0};
        auto sweep = [&](std::vector<std::string>& out) {
            try {
                Database own(owned.url());
                MarketplaceStore mine(own);
                while (!go) std::this_thread::yield();
                out = mine.expire(kNow);
            } catch (const std::exception&) {
                ++failed;
            }
        };
        std::thread a(sweep, std::ref(first)), b(sweep, std::ref(second));
        go = true;
        a.join();
        b.join();
        assert(failed == 0);
        std::vector<std::string> all = first;
        all.insert(all.end(), second.begin(), second.end());
        std::sort(all.begin(), all.end());
        assert(all.size() == kDue && std::adjacent_find(all.begin(), all.end()) == all.end());
        assert(scalar(database, "select count(*) from node.marketplace_listings where status = 3") == kDue);
        for (unsigned n = 0; n < kDue; ++n)
            in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, listing(40 + n).id, kNode, kSeller, 3); });
    }
    std::cout << "  [ok] two sweeps at once return each due id once\n";

    // A node's marketplace closes (migration 200): the nodes that hold listings are read with their count, a node's listings are read whatever their status, and a listing is taken
    // back at its node whatever its time -- LISTED and not due, or EXPIRED -- once, the node's header version bumped once, the item out of the registry; a sold-out, absent or
    // elsewhere id finds nothing and changes nothing.
    {
        const auto at_node = [&](unsigned n, uint32_t quantity, int64_t node, double issued = kNow) {
            auto l = listing(n, quantity, issued);
            l.node = node;
            return l;
        };
        in_transaction(database, [&](Session& s) {
            MarketplaceStore::insert_listing(s, listing(80, 4));                       // LISTED, three days from its time
            MarketplaceStore::insert_listing(s, listing(81, 3, kNow - 300000.0));      // past its time: EXPIRED by the sweep below
            MarketplaceStore::insert_listing(s, listing(82, 2));
            MarketplaceStore::insert_listing(s, at_node(83, 5, kOtherNode));
        });
        assert(store.expire(kNow).size() == 1);
        using Nodes = std::vector<std::pair<int64_t, int32_t>>;
        const auto nodes = [&] {
            auto session = database.session();
            return MarketplaceStore::listing_nodes(session);
        };
        const auto at = [&](int64_t node) {
            auto session = database.session();
            return MarketplaceStore::listings_at(session, node);
        };
        const auto closed = [&](const std::string& id, int64_t node) {
            MarketplaceListingRow taken;
            in_transaction(database, [&](Session& s) { taken = MarketplaceStore::take_closed(s, id, node); });
            return taken;
        };
        // A listing that is not there as named: take_closed throws Gone, as take_expired does, and the transaction rolls back.
        const auto not_there = [&](const std::string& id, int64_t node) { return gone(database, [&](Session& s) { MarketplaceStore::take_closed(s, id, node); }); };
        const auto version_of = [&](int64_t node) { return store.headers(node, kSeller, kNow).version; };
        assert((nodes() == Nodes{{kNode, 3}, {kOtherNode, 1}}));
        {
            const auto rows = at(kNode);  // by issue: 81 is the oldest, 80 and 82 share a time and go by id
            assert(rows.size() == 3 && rows[0].id == listing(81).id && rows[0].status == 3 && rows[1] == listing(80, 4) && rows[2].id == listing(82).id && rows[2].status == 0);
            assert(at(kOtherNode).size() == 1 && at(kOtherNode)[0] == at_node(83, 5, kOtherNode) && at(0x777).empty());
        }
        const auto node_version = version_of(kNode), other_node_version = version_of(kOtherNode);
        // LISTED and not due: taken as it was, with its seller's name; its item leaves the registry; one bump.
        const auto first = closed(listing(80).id, kNode);
        assert(first == listing(80, 4) && version_of(kNode) == node_version + 1);
        assert(scalar(database, "select count(*) from item.instances where instance_id = '" + listing(80).item.id + "'") == 0);
        assert(!store.listing(listing(80).id));
        // Once: the second call is refused, finds nothing and bumps nothing; the refusal names the listing and the node.
        assert(not_there(listing(80).id, kNode) && version_of(kNode) == node_version + 1);
        try {
            in_transaction(database, [&](Session& s) { MarketplaceStore::take_closed(s, listing(80).id, kNode); });
            assert(false);
        } catch (const MarketplaceRefused& refused) {
            const std::string what = refused.what();
            assert(refused.reason() == MarketplaceRefused::Reason::Gone && what.find(listing(80).id) != std::string::npos && what.find(std::to_string(kNode)) != std::string::npos);
        }
        // EXPIRED: taken too.
        const auto expired = closed(listing(81).id, kNode);
        assert(expired.status == 3 && expired.item.quantity == 3 && expired.seller_name == "Seller" && version_of(kNode) == node_version + 2);
        // At another node it is not there: refused, nothing taken, nothing bumped, the row stays.
        assert(not_there(listing(82).id, kOtherNode) && store.listing(listing(82).id) && version_of(kNode) == node_version + 2 && version_of(kOtherNode) == other_node_version);
        // Sold out (the purchase's last unit deletes the row) and an id that never was: refused.
        in_transaction(database, [&](Session& s) { MarketplaceStore::take(s, listing(82).id, kNode, 2, kNow + 10); });
        assert(not_there(listing(82).id, kNode) && not_there(id_of(0xdead), kNode));
        assert(at(kNode).empty() && (nodes() == Nodes{{kOtherNode, 1}}));
        // The other node's own, then nothing holds a listing.
        const auto last = closed(listing(83).id, kOtherNode);
        assert(last.node == kOtherNode && last == at_node(83, 5, kOtherNode) && version_of(kOtherNode) == other_node_version + 1);
        assert(nodes().empty() && held(store).empty());
    }
    std::cout << "  [ok] a closed node's listings are read and taken back whatever their time, once, with one bump\n";

    // A description is an upsert on (node, character): it replaces the text of the storefront that is there, and makes the storefront
    // when there is none, so a seller with nothing listed may describe (our choice, docs/marketplace.md "Not known"). Both bump the version.
    in_transaction(database, [&](Session& s) { MarketplaceStore::set_description(s, kNode, kSeller, "Wood for sale", kNow + 1); });
    assert(store.headers(kNode, kSeller, kNow).storefronts.at(0).description == "Wood for sale");
    assert(store.headers(kNode, kSeller, kNow).storefronts.at(0).issued_at == kNow);  // replacing the text leaves the row's issued_at
    const auto version_before = store.headers(kNode, kBuyer, kNow).version;
    in_transaction(database, [&](Session& s) { MarketplaceStore::set_description(s, kNode, kBuyer, "Buyer words", kNow + 2); });
    const auto of_buyer = [&](const std::string& requester) {
        const auto header = store.headers(kNode, requester, kNow);
        std::vector<MarketplaceStorefrontRow> mine;
        for (const auto& front : header.storefronts)
            if (front.character == kBuyer) mine.push_back(front);
        return std::make_pair(header.version, mine);
    };
    {
        const auto [version_after, own] = of_buyer(kBuyer);
        assert(own.size() == 1 && own[0].description == "Buyer words" && own[0].name == "Buyer" && own[0].issued_at == kNow + 2);
        assert(version_after == version_before + 1);
        assert(of_buyer(kOther).second.empty());  // with nothing listed, only its owner sees it
    }
    // A first listing keeps the text (ensure_storefront does nothing on the row that is there) and shows it to the others.
    auto buyers = listing(70);
    buyers.seller = kBuyer;
    buyers.seller_name = "Buyer";
    in_transaction(database, [&](Session& s) {
        assert(!MarketplaceStore::ensure_storefront(s, kNode, kBuyer, "Buyer's Storefront", kNow + 3));
        MarketplaceStore::insert_listing(s, buyers);
    });
    {
        const auto seen = of_buyer(kOther).second;
        assert(seen.size() == 1 && seen[0].description == "Buyer words");
    }
    // The storefront outlives its last listing (nothing deletes it), and then only its owner sees it again.
    in_transaction(database, [&](Session& s) { MarketplaceStore::remove(s, buyers.id, kNode, kBuyer, static_cast<int32_t>(buyers.item.quantity)); });
    assert(of_buyer(kBuyer).second.size() == 1 && of_buyer(kBuyer).second[0].description == "Buyer words" && of_buyer(kOther).second.empty());
    // A sale, paid at the sale or owed.
    in_transaction(database, [&](Session& s) {
        MarketplaceStore::insert_sale(s, {listing(1).id, kNode, kSeller, kBuyer, 0x63484c5856bcULL, "Oak Wood", 5, 100, 50, kNow, true});
        MarketplaceStore::insert_sale(s, {listing(2).id, kNode, kSeller, kBuyer, 0x63484c5856bcULL, "Oak Wood", 1, 100, 10, kNow, false});
    });
    assert(scalar(database, "select count(*) from economy.marketplace_sales where paid_at is null") == 1);
    assert(scalar(database, "select count(*) from economy.marketplace_sales where paid_by = 1 and paid_at = sold_at") == 1);
    std::cout << "  [ok] a description makes its storefront or replaces the text; a sale row is paid or owed\n";

    // The schema again: nothing to run, nothing moved.
    assert(apply_schema(database) == version);
    assert(scalar(database, "select count(*) from node.marketplace_storefronts") == 3);  // the seller's at both nodes, the buyer's at kNode
    std::cout << "test_marketplace_store: OK\n";
    return 0;
}
