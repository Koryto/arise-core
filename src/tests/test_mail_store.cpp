#ifdef NDEBUG
#undef NDEBUG
#endif
// MailStore (features/mail/storage/mail_store.h, migration 111, docs/mail.md "Storage") against a real database: a mail and its
// items round-trip with every item column, the header list leaves out DELETED mails and runs in ascending issue; the flags are
// only ever OR'd, and the bulk delete skips a mail that still holds an unclaimed attachment; a claim's guarded takes refuse a
// second claim -- changing nothing -- and eight racing claims of one mail's money credit it once; an attached instance that is
// also put in a bag fails 23505 at COMMIT (the registry); a listing's item moves to a mail under the same instance id; the
// sweep keeps an unclaimed past-expiry mail and removes claimed and deleted ones; unique(marketplace_sale) and the owed-sale
// guard pay a sale once; and the schema applied again changes nothing.
//
// Skipped without AOC_DATABASE_URL, like every Postgres test; runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/mail/storage/mail_store.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "storage/postgres/schema.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

using namespace aoc::storage::pg;

namespace {

const std::string kReader = "00000000000000000000000000000d01", kOther = "00000000000000000000000000000d02";
constexpr int64_t kNowMs = 1'790'000'000'000LL;
constexpr int64_t kThirtyDays = 2'592'000'000LL;
constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;  // the Copper CurrencyDef

std::string id_of(unsigned n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

aoc::items::ItemInstance oak(unsigned n, uint32_t quantity = 5) {
    aoc::items::ItemInstance item;
    item.id = id_of(0x2000 + n);
    item.variant = {0x63484c5856bcULL, 0};
    item.quantity = quantity;
    item.creation = aoc::items::ItemCreationState{7, 0.5f, 639057512277650000ULL};
    item.crate = aoc::items::CrateOrigin{"", 0x62d024b45678ULL};
    item.enchantment = 1;
    return item;
}

MailRow mail(unsigned n, uint64_t copper, std::vector<MailItemRow> items = {}, int64_t issued = kNowMs) {
    MailRow out;
    out.id = id_of(0x1000 + n);
    out.character = kReader;
    out.sender = "System";
    out.title = "Test mail " + std::to_string(n);
    out.body = "A body.";
    out.issued_ms = issued;
    out.expires_ms = issued + kThirtyDays;
    out.copper = copper;
    out.items = std::move(items);
    return out;
}

void in_transaction(Database& database, const std::function<void(Session&)>& run) {
    auto session = database.session();
    Transaction transaction(session);
    run(session);
    transaction.commit();
}

bool gone(const std::function<void()>& run) {
    try {
        run();
    } catch (const MailRefused& refused) {
        return refused.reason() == MailRefused::Reason::Gone;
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

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_mail_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_mail_store");
    Database database(owned.url());
    const auto version = apply_schema(database);
    assert(version >= 111);
    for (const auto* id : {&kReader, &kOther})
        database.session().exec("insert into player.characters (id, name, class_name, level) values ($1,$2,'Fighter',10)",
                                {*id, *id == kReader ? "Reader" : "Other"});
    MailStore store(database);
    store.probe();

    // A mail and its items round-trip, every item column; the attached instances are registered under item.mail_items.
    const auto first = mail(1, 1234, {{0, oak(1)}, {1, oak(2, 3)}}, kNowMs);
    in_transaction(database, [&](Session& s) { MailStore::insert(s, first); });
    {
        const auto read = store.mail(kReader, first.id);
        assert(read && read->sender == "System" && read->title == first.title && read->copper == 1234 && !read->copper_claimed);
        assert(read->items.size() == 2 && read->items[0].item == oak(1) && read->items[1].item == oak(2, 3));
        assert(!read->items[0].claimed && read->has_attachments && read->holds_unclaimed);
        assert(!store.mail(kOther, first.id));  // not the other character's
    }
    assert(scalar(database, "select count(*) from item.instances where location = 'item.mail_items'") == 2);
    std::cout << "  [ok] a mail and its items round-trip; the attached instances are registered\n";

    // The header list: not DELETED, ascending issue, the newest `limit`; the unread count is (flags & 7) = 0.
    in_transaction(database, [&](Session& s) {
        MailStore::insert(s, mail(2, 0, {}, kNowMs - 2000));
        MailStore::insert(s, mail(3, 0, {}, kNowMs - 1000));
    });
    {
        const auto list = store.headers(kReader, 200);
        assert(list.size() == 3 && list[0].id == id_of(0x1002) && list[1].id == id_of(0x1003) && list[2].id == first.id);
        assert(!list[0].has_attachments && list[2].has_attachments);
        const auto newest = store.headers(kReader, 2);
        assert(newest.size() == 2 && newest[0].id == id_of(0x1003) && newest[1].id == first.id);
        assert(store.unread(kReader) == 3 && store.unread(kOther) == 0);
    }
    // OR'd, never replaced: read 4, then a stale 2 on a stored 5 answers 7 (retail's DELETE capture).
    {
        auto f = store.or_flags(kReader, {id_of(0x1002)}, kMailRead, false);
        assert(f.size() == 1 && f[0].before == 0 && f[0].after == 4);
        database.session().exec("update player.mail set status_flags = 5 where id = $1", {id_of(0x1003)});
        f = store.or_flags(kReader, {id_of(0x1003)}, kMailDeleted, false);
        assert(f.size() == 1 && f[0].before == 5 && f[0].after == 7);
        assert(store.headers(kReader, 200).size() == 2);  // the DELETED one leaves the list
        assert(store.recent(kReader, 10).size() == 3);    // and stays in the store
        assert(store.unread(kReader) == 1);
        // The bulk delete skips a mail with an unclaimed attachment; the other's ids are not touched.
        f = store.or_flags(kReader, {first.id, id_of(0x1002)}, kMailDeleted, true);
        assert(f.size() == 1 && f[0].id == id_of(0x1002) && f[0].after == 6);
        assert(store.or_flags(kOther, {first.id}, kMailDeleted, false).empty());
    }
    std::cout << "  [ok] the list leaves DELETED mails out in ascending issue; the flags are OR'd; the bulk delete keeps attachments\n";

    // A claim: the items (guarded deletes, claimed copies at the same slots) and the money, one transaction; a second claim of the
    // same finds nothing and changes nothing.
    in_transaction(database, [&](Session& s) {
        MailStore::take_items(s, kReader, first.id, {{0, oak(1)}}, kNowMs + 1);
        assert(MailStore::mark_claimed_if_done(s, first.id) == 0);  // slot 1 and the money are left
    });
    assert(gone([&] { in_transaction(database, [&](Session& s) { MailStore::take_items(s, kReader, first.id, {{0, oak(1)}}, kNowMs); }); }));
    assert(gone([&] { in_transaction(database, [&](Session& s) { MailStore::take_items(s, kOther, first.id, {{1, oak(2, 3)}}, kNowMs); }); }));
    {
        const auto read = store.mail(kReader, first.id);
        assert(read->items.size() == 2 && read->items[0].claimed && read->items[0].item.id == oak(1).id && !read->items[1].claimed);
    }
    // Eight racing claims of the money credit it once.
    {
        std::atomic<int> won{0}, refused{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; ++i)
            threads.emplace_back([&] {
                try {
                    const auto claim = store.claim_copper(kReader, first.id, kCopper);
                    assert(claim.copper == 1234);
                    ++won;
                } catch (const MailRefused&) {
                    ++refused;
                }
            });
        for (auto& t : threads) t.join();
        assert(won == 1 && refused == 7);
        assert(scalar(database, "select amount from economy.character_currencies where character_id = '" + kReader +
                                    "' and currency_def = " + std::to_string(kCopper)) == 1234);
    }
    in_transaction(database, [&](Session& s) {
        MailStore::take_items(s, kReader, first.id, {{1, oak(2, 3)}}, kNowMs + 2);
        assert(MailStore::mark_claimed_if_done(s, first.id) == kMailClaimed);  // nothing left: CLAIMED
    });
    assert(gone([&] { store.claim_copper(kReader, first.id, kCopper); }));
    assert(scalar(database, "select count(*) from item.instances where location = 'item.mail_items'") == 0);
    assert(scalar(database, "select count(*) from item.mail_claimed_items where mail_id = '" + first.id + "'") == 2);
    std::cout << "  [ok] a claim's guarded takes; a second claim is refused; eight racing money claims credit once\n";

    // The registry: an attached instance also put in a bag fails 23505 at COMMIT.
    in_transaction(database, [&](Session& s) { MailStore::insert(s, mail(4, 0, {{0, oak(4)}})); });
    assert(throws_with(
        [&] {
            in_transaction(database, [&](Session& s) {
                s.exec("insert into item.warehouse_items (character_id, node_id, container_record, slot, instance_id, item_id, variation_id,"
                       " quantity) values ($1, 1, 1, 0, $2, 1, 0, 1)",
                       {kReader, oak(4).id});
            });
        },
        "23505"));
    std::cout << "  [ok] an attached instance cannot also enter another table\n";

    // A listing's item moves to a mail under the same instance id, in one transaction.
    {
        MarketplaceListingRow listing;
        listing.id = id_of(0x3001);
        listing.node = 0x62d024b45678LL;
        listing.seller = kReader;
        listing.item = oak(9, 3);
        listing.item_name = "Oak Wood";
        listing.price = 100;
        listing.issued_at = 1'790'000'000.0;
        listing.expires_at = listing.issued_at + 259200.0;
        in_transaction(database, [&](Session& s) { MarketplaceStore::insert_listing(s, listing); });
        in_transaction(database, [&](Session& s) {
            s.exec("delete from node.marketplace_listings where id = $1", {listing.id});
            auto returned = mail(5, 0, {{0, listing.item}});
            returned.kind = MailKind::MarketplaceReturn;
            returned.listing_id = listing.id;
            MailStore::insert(s, returned);
        });
        assert(scalar(database, "select count(*) from item.instances where instance_id = '" + oak(9).id +
                                    "' and location = 'item.mail_items'") == 1);
        assert(store.mail(kReader, id_of(0x1005))->items.at(0).item.id == oak(9).id);
    }
    std::cout << "  [ok] a listing's item moves to a mail under the same instance id\n";

    // The sweep: past expiry, the claimed and the deleted go (a deleted mail's items with it), an unclaimed one stays.
    {
        in_transaction(database, [&](Session& s) { MailStore::insert(s, mail(6, 50)); });  // unclaimed money
        database.session().exec("update player.mail set status_flags = status_flags | 2 where id = $1", {id_of(0x1004)});
        assert(store.expire_now(kReader, kNowMs + 10) >= 6);
        const auto swept = store.sweep(kNowMs + 10, 200);
        std::set<std::string> ids;
        for (const auto& s : swept) ids.insert(s.id);
        assert(ids.count(first.id) && ids.count(id_of(0x1003)) && ids.count(id_of(0x1004)) && ids.count(id_of(0x1002)));
        assert(!ids.count(id_of(0x1005)) && !ids.count(id_of(0x1006)));  // an unclaimed item, unclaimed money: kept
        for (const auto& s : swept)
            if (s.id == id_of(0x1004)) assert(s.discarded.size() == 1 && s.discarded[0].id == oak(4).id);
        assert(store.mail(kReader, id_of(0x1005)) && store.mail(kReader, id_of(0x1006)) && !store.mail(kReader, first.id));
        assert(store.sweep(kNowMs + 10, 200).empty());
    }
    std::cout << "  [ok] the sweep removes the claimed and the deleted past expiry and keeps an unclaimed mail\n";

    // Once only: a second mail of one sale is refused (unique), and the owed-sale guard pays a sale once.
    {
        MarketplaceSaleRow sale{id_of(0x3002), 0x62d024b45678LL, kReader, kOther, 0x63484c5856bcULL, "Oak Wood", 2, 100, 20,
                                1'790'000'000.0, false};
        in_transaction(database, [&](Session& s) { MarketplaceStore::insert_sale(s, sale); });
        const auto owed = store.owed_sales(100);
        assert(owed.size() == 1 && owed[0].seller == kReader && owed[0].quantity == 2 && owed[0].price == 100);
        auto sold = mail(7, 200);
        sold.kind = MailKind::MarketplaceSale;
        assert(store.mail_owed_sale(owed[0], sold, 1'790'000'100.0));
        auto again = mail(8, 200);
        again.kind = MailKind::MarketplaceSale;
        assert(!store.mail_owed_sale(owed[0], again, 1'790'000'200.0));
        assert(store.owed_sales(100).empty());
        assert(throws_with(
            [&] {
                in_transaction(database, [&](Session& s) {
                    auto twice = mail(9, 200);
                    twice.marketplace_sale = owed[0].id;
                    MailStore::insert(s, twice);
                });
            },
            "23505"));
        assert(scalar(database, "select paid_by from economy.marketplace_sales where id = " + std::to_string(owed[0].id)) == 2);
    }
    std::cout << "  [ok] a sale is mailed once: the owed-sale guard and unique(marketplace_sale)\n";

    // The schema applied again changes nothing.
    assert(apply_schema(database) == version);
    assert(store.mail(kReader, id_of(0x1005)).has_value());
    std::cout << "test_mail_store: all passed\n";
    return 0;
}
