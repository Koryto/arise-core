#ifdef NDEBUG
#undef NDEBUG
#endif
// MarketplaceStoreReads (features/marketplace/storage/marketplace_store_reads.h) against a real database: the reads return what
// MarketplaceStore wrote; a read blocked past its statement_timeout fails with 57014 and the next call on the same object works;
// after pg_terminate_backend on the object's connection the next call reconnects (one repeat inside the call) and returns the rows.
// The connection options are checked on the URL without a database.
//
// Skipped without AOC_DATABASE_URL (the URL part runs anyway); runs in a database of its own (pg_test_schema.h).
#include "tests/pg_test_schema.h"
#include "features/marketplace/storage/marketplace_store_reads.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>

using namespace aoc::storage::pg;

namespace {

const std::string kSeller = "00000000000000000000000000000c01";
constexpr int64_t kNode = 0x62d024b45678LL;
constexpr double kNow = 1'781'000'000.0 + 13'000'000.5;

std::string id_of(unsigned n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

MarketplaceListingRow listing(unsigned n) {
    MarketplaceListingRow out;
    out.id = id_of(0x1000 + n);
    out.node = kNode;
    out.seller = kSeller;
    out.seller_name = "Seller";
    out.item.id = id_of(0x2000 + n);
    out.item.variant = {0x63484c5856bcULL, 0};
    out.item.quantity = 20;
    out.item.creation = aoc::items::ItemCreationState{7, 0.5f, 639057512277650000ULL};
    out.item.crate = aoc::items::CrateOrigin{"", 0x62d024b45678ULL};
    out.item_name = "Oak Wood";
    out.price = 100;
    out.issued_at = kNow;
    out.expires_at = kNow + 259200.0;
    return out;
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

void test_url() {
    const auto keyword = reads_connection_url("host=db dbname=arise");
    assert(has(keyword, "host=db dbname=arise connect_timeout=5") && has(keyword, "tcp_user_timeout=10000") &&
           has(keyword, "keepalives=1") && has(keyword, "application_name=aoc_marketplace_reads"));
    const auto uri = reads_connection_url("postgresql://aoc:pw@db:5432/arise");
    assert(uri.rfind("postgresql://aoc:pw@db:5432/arise?connect_timeout=5&", 0) == 0 && has(uri, "&keepalives_count=3"));
    const auto more = reads_connection_url("postgres://aoc@db/arise?sslmode=require");
    assert(has(more, "?sslmode=require&connect_timeout=5") && !has(more, "?connect_timeout"));
    // A value the URL names stays the URL's.
    const auto own = reads_connection_url("host=db connect_timeout=30");
    assert(has(own, "connect_timeout=30") && !has(own, "connect_timeout=5"));
    std::cout << "  [ok] the connection options are added once, where the URL does not name them\n";
}

}  // namespace

int main() {
    test_url();
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_store_reads: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_store_reads");
    Database writer(owned.url());
    assert(apply_schema(writer) >= 125);
    writer.session().exec("insert into player.characters (id, name, class_name, level) values ($1,'Seller','Fighter',10)", {kSeller});
    {
        auto session = writer.session();
        Transaction transaction(session);
        MarketplaceStore::ensure_storefront(session, kNode, kSeller, "Seller's Storefront", kNow);
        MarketplaceStore::insert_listing(session, listing(1));
        transaction.commit();
    }

    MarketplaceStoreReads reads(owned.url(), std::chrono::milliseconds(300));
    MarketplaceStore store(writer);

    // Every read returns what the store holds.
    const auto check = [&] {
        assert(reads.live(kNode, kNow + 1) == store.live(kNode, kNow + 1) && reads.live(kNode, kNow + 1).size() == 1);
        assert(reads.live(kNode, kNow + 1)[0] == listing(1));
        assert(reads.listings(kNode, kSeller) == store.listings(kNode, kSeller));
        assert(reads.count(kNode, kSeller) == 1);
        assert(reads.due(kNow + 259201.0, 10).size() == 1 && reads.due(kNow + 1, 10).empty());
        const auto headers = reads.headers(kNode, kSeller, kNow + 1);
        assert(headers.version == store.headers(kNode, kSeller, kNow + 1).version && headers.storefronts.size() == 1);
    };
    check();
    std::cout << "  [ok] the reads return what the store wrote\n";

    // statement_timeout: a lock on the listings table another connection holds blocks the read past 300 ms.
    {
        auto holder = writer.session();
        Transaction transaction(holder);
        holder.exec("lock table node.marketplace_listings in access exclusive mode");
        const auto begun = std::chrono::steady_clock::now();
        bool timed_out = false;
        try {
            reads.live(kNode, kNow + 1);
        } catch (const DatabaseError& error) {
            timed_out = error.is("57014");
        }
        const auto waited = std::chrono::steady_clock::now() - begun;
        assert(timed_out);
        assert(waited >= std::chrono::milliseconds(250) && waited < std::chrono::seconds(5));
    }
    check();  // lock released, the same object reads again
    std::cout << "  [ok] a read over its statement timeout fails with 57014; the next call on the same object works\n";

    // A connection the server killed: the call reconnects and answers.
    const auto killed = writer.session().exec(
        "select count(*) from (select pg_terminate_backend(pid) from pg_stat_activity where application_name = '" +
        std::string(kReadsApplicationName) + "' and datname = current_database()) k");
    assert(killed.integer(0, 0) == 1);
    check();
    check();
    assert(writer.session().exec("select count(*) from pg_stat_activity where application_name = '" + std::string(kReadsApplicationName) +
                                 "' and datname = current_database()").integer(0, 0) == 1);
    std::cout << "  [ok] after pg_terminate_backend the next call reconnects (one repeat inside the call) and returns the rows\n";

    // A database that is down when the object is made: nothing is opened then, every call throws until it answers, and the first call
    // after that opens the connection (no restart). `allow_connections false` makes the database refuse every login, as a down one does.
    {
        const aoc::test::OwnDatabase late(url, "aoc_test_marketplace_store_reads_late");
        {
            Database setup(late.url());
            apply_schema(setup);
        }
        const auto allow = [&](bool on) {
            writer.session().exec(std::string("alter database ") + late.name() + (on ? " with allow_connections true" : " with allow_connections false"));
        };
        allow(false);
        MarketplaceStoreReads lazy(late.url(), std::chrono::milliseconds(300));  // does not throw: nothing is opened
        for (int attempt = 0; attempt < 2; ++attempt) {  // a failed open leaves nothing behind: the next call tries again
            bool refused = false;
            try {
                lazy.count(kNode, kSeller);
            } catch (const DatabaseError&) {
                refused = true;
            }
            assert(refused);
        }
        bool database_refused = false;
        try {
            lazy.database();
        } catch (const DatabaseError&) {
            database_refused = true;
        }
        assert(database_refused);
        allow(true);
        assert(lazy.count(kNode, kSeller) == 0);
        assert(lazy.database().session().exec("select 1").integer(0, 0) == 1);  // the stored steps use the same connection
    }
    std::cout << "  [ok] a database down at construction: calls throw, then the first call after it is up opens the connection\n";
    return 0;
}
