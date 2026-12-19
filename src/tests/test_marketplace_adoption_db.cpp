// MarketplaceAdoption on the real stores (features/marketplace/net/marketplace_adoption.h): after a worker's stored step, memory equals the database
// whichever writer of the same purse committed first (docs/marketplace.md "Storage", the tests purse_newer_writer and
// purse_older_writer). Memory is a real WorldState (WorldState::purse_generation) for the buyer's and the seller's purse and a counter that moves like
// NodePlots::copper_generation for the treasury; the database is the real wallet and node tables, written by run_marketplace_write and by
// WalletStore::adjust / NodePlotStore::credit_copper for the other writer.
//
//   - purse_newer_writer: the other writer commits AFTER the job and adopts into memory BEFORE the job's continuation runs. The job's value is the
//     older one; adopting it would turn memory back (900 over the database's 950).
//   - purse_older_writer: the other writer commits BEFORE the job but adopts its (older) value after the plan was stamped. Leaving memory alone
//     would keep that older value (1050 over the database's 950).
// Both end with the rereads the adoption asked for run on the worker's connection and handed back, for the buyer, the seller and the treasury.
//
// Needs AOC_DATABASE_URL and skips without one; a database of its own (OwnDatabase). Every check throws rather than assert()s.
#include "features/marketplace/net/marketplace_adoption.h"
#include "features/marketplace/net/marketplace_write.h"

#include "features/marketplace/storage/marketplace_store_reads.h"
#include "features/plots/storage/node_plot_store.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::marketplace;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
constexpr int64_t kNode = 0x62d024b45678LL;
const std::string kBuyer = "00000000000000000000000000000b01", kSeller = "00000000000000000000000000000c01";

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

struct Characters final : aoc::net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return {}; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<aoc::world::CharacterIdentity> find(const std::string&) const override { return {}; }
};

/// Memory: a real WorldState for the purses, a counter for the treasury that moves as NodePlots::copper_generation does.
struct Memory final : IMarketplaceAdoptionEdges {
    Characters characters;
    aoc::net::world_state::WorldState world{characters};
    int64_t treasury = 0;
    uint64_t treasury_clock = 0;

    Memory() {
        for (const auto& [id, name] : {std::pair<std::string, std::string>{kBuyer, "Buyer"}, std::pair<std::string, std::string>{kSeller, "Seller"}})
            check(world.login_transient("conn-" + name, aoc::world::CharacterIdentity{id, "world", name, "Fighter", 0, 10}), "login");
    }
    int64_t purse(const std::string& id) const {
        const auto state = world.snapshot(id == kBuyer ? "conn-Buyer" : "conn-Seller");
        return static_cast<int64_t>(state->currencies.at(kCopper));
    }
    std::optional<std::string> connection_of(const std::string&) const override { return std::nullopt; }
    std::optional<uint64_t> bags_revision(const std::string&) const override { return std::nullopt; }
    std::optional<uint64_t> mail_generation(const std::string&) const override { return std::nullopt; }
    void announce_unread(const std::string&, int32_t) override {}
    void put_bags(aoc::items::InventorySnapshot) override {}
    void resend_containers(const std::string&) override {}
    std::optional<uint64_t> purse_generation(const std::string& character) const override { return world.purse_generation(character); }
    void adopt_purse(const std::string& character, uint64_t currency, int64_t stored) override {
        check(world.set_currency(character, currency, static_cast<uint64_t>(stored)), "set_currency");
    }
    uint64_t treasury_generation(int64_t) const override { return treasury_clock; }
    void adopt_treasury(int64_t, int64_t stored) override {
        treasury = stored;
        ++treasury_clock;
    }
};

int64_t stored_treasury(Database& database) { return database.session().exec("select copper from node_inventories where node_guid = $1", {std::to_string(kNode)}).integer(0, 0); }

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_marketplace_adoption_db: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_marketplace_adoption");
        Database database(owned.url());
        check(apply_schema(database) >= 125, "the schema is migrated");
        for (const auto& [id, name] : {std::pair{kSeller, "Seller"}, std::pair{kBuyer, "Buyer"}})
            database.session().exec("insert into player.characters (id, name, class_name, level) values ($1, $2, 'Fighter', 10)", {id, name});
        Database writer(reads_connection_url(owned.url()), 1);  // the worker's connection
        WalletStore wallets(database);

        // One scenario: the job pays 100 from the buyer, 200 to the seller, 30 to the treasury; another writer moves each of the three by +50 / +7 / +11.
        // `newer`: that writer commits after the job and adopts before the continuation. Else: it commits before the job and adopts after the stamp.
        const auto scenario = [&](bool newer) {
            const std::string name = newer ? "purse_newer_writer" : "purse_older_writer";
            database.session().exec("delete from character_currencies");
            database.session().exec("delete from node_inventories");
            wallets.adjust(kBuyer, kCopper, 1000, aoc::test::kSeedMoney);
            wallets.adjust(kSeller, kCopper, 500, aoc::test::kSeedMoney);
            {
                auto session = database.session();
                NodePlotStore::credit_copper(session, kNode, 20, aoc::test::kSeedMoney);
            }
            Memory memory;
            MarketplaceAdoption adoption(memory);
            memory.adopt_purse(kBuyer, kCopper, 1000);
            memory.adopt_purse(kSeller, kCopper, 500);
            memory.adopt_treasury(kNode, 20);

            // The plan's stamps.
            const auto buyer_stamp = memory.purse_generation(kBuyer);
            const auto seller_stamp = memory.purse_generation(kSeller);
            const uint64_t treasury_stamp = memory.treasury_generation(kNode);

            struct Other { int64_t buyer, seller, treasury; };
            const auto other_commits = [&] {
                Other value{};
                value.buyer = wallets.adjust(kBuyer, kCopper, 50, aoc::test::kSeedMoney);
                value.seller = wallets.adjust(kSeller, kCopper, 7, aoc::test::kSeedMoney);
                auto session = database.session();
                value.treasury = NodePlotStore::credit_copper(session, kNode, 11, aoc::test::kSeedMoney);
                return value;
            };
            const auto other_adopts = [&](const Other& value) {
                memory.adopt_purse(kBuyer, kCopper, value.buyer);
                memory.adopt_purse(kSeller, kCopper, value.seller);
                memory.adopt_treasury(kNode, value.treasury);
            };

            Other other{};
            if (!newer) other = other_commits();
            MarketplaceWriteJob job;
            job.character = kBuyer;
            job.currency = kCopper;
            job.delta = -100;
            job.delta_tag = aoc::test::kSeedMoney;
            job.seller = kSeller;
            job.pay_seller = 200;
            job.node = kNode;
            job.credited = 30;
            const auto result = run_marketplace_write(writer, job);
            check(result.outcome == MarketplaceWriteOutcome::Done, name + ": the job commits: " + result.what);
            if (newer) other = other_commits();
            other_adopts(other);

            // The continuation.
            std::vector<MarketplaceReread> rereads;
            const auto take = [&](const MarketplaceAdoption::Adopted& adopted) {
                if (adopted.reread) rereads.push_back(*adopted.reread);
            };
            take(adoption.adopt_purse(kBuyer, kCopper, buyer_stamp, *result.buyer_balance));
            take(adoption.adopt_purse(kSeller, kCopper, seller_stamp, *result.seller_balance));
            take(adoption.adopt_treasury(kNode, treasury_stamp, *result.treasury));
            const size_t asked = rereads.size();
            while (!rereads.empty()) {
                const auto read = rereads.back();
                rereads.pop_back();
                const int64_t stored = read.kind == MarketplaceReread::Kind::Treasury ? read_stored_treasury(writer, read.node)
                                                                                      : read_stored_purse(writer, read.character, read.currency);
                take(adoption.adopt_read(read, stored));
            }
            check(wallets.adjust(kBuyer, kCopper, 0, aoc::test::kSeedMoney) == 950 && memory.purse(kBuyer) == 950, name + ": the buyer's memory " + std::to_string(memory.purse(kBuyer)) + " equals the database's 950");
            check(wallets.adjust(kSeller, kCopper, 0, aoc::test::kSeedMoney) == 707 && memory.purse(kSeller) == 707, name + ": the seller's memory " + std::to_string(memory.purse(kSeller)) + " equals the database's 707");
            check(stored_treasury(database) == 61 && memory.treasury == 61, name + ": the treasury's memory " + std::to_string(memory.treasury) + " equals the database's 61");
            check(asked == 3, name + ": all three moved, so all three were read");
        };
        scenario(true);
        scenario(false);

        // An unmoved purse takes the job's value without a read.
        {
            wallets.adjust(kBuyer, kCopper, 0, aoc::test::kSeedMoney);
            Memory memory;
            MarketplaceAdoption adoption(memory);
            memory.adopt_purse(kBuyer, kCopper, 950);
            const auto stamp = memory.purse_generation(kBuyer);
            MarketplaceWriteJob job;
            job.character = kBuyer;
            job.currency = kCopper;
            job.delta = -50;
            job.delta_tag = aoc::test::kSeedMoney;
            const auto result = run_marketplace_write(writer, job);
            check(result.outcome == MarketplaceWriteOutcome::Done && result.buyer_balance == 900, "the job commits");
            const auto adopted = adoption.adopt_purse(kBuyer, kCopper, stamp, *result.buyer_balance);
            check(adopted.applied && !adopted.reread && memory.purse(kBuyer) == 900 && wallets.adjust(kBuyer, kCopper, 0, aoc::test::kSeedMoney) == 900, "no other writer: memory takes the job's 900");
        }
    } catch (const std::exception& error) {
        std::cerr << "test_marketplace_adoption_db: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_marketplace_adoption_db: all checks passed\n";
    return 0;
}
