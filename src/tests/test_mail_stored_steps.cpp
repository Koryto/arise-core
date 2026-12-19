// The mail's stored steps as GameServer composes them (net/game_server/mail.inl, marketplace.inl; docs/mail.md), run against a
// real database -- the parts test_mail (a recording sink) and test_mail_store (MailStore's statements one by one) do not reach:
//
//   * a claim with items and money: CharacterPersistence::store_with_money with the items granted under new ids, the copper's
//     economy.adjust, and MailStore::take_items + take_copper + mark_claimed_if_done as its `also` -- ONE commit; the wallet in
//     memory adopts the stored balance only after it; a second run of the same claim is refused as Gone and moves nothing;
//   * a claim whose items do not fit (the bag change throws, as grant_all's NoRoom does) stores nothing at all, and an inventory
//     change that saves nothing is refused by with_companion; the money is then claimed alone (MailStore::claim_copper);
//   * an expired listing's return (marketplace_return_expired, which runs on the market's worker in a return job; the seller's pip,
//     mail_->delivered, is IMarketplaceSink::announce_unread on the game thread): MarketplaceStore::take_expired + MailStore::insert
//     in one transaction, the instance keeping its id; a listing not yet due, or already gone, is refused and nothing is mailed;
//   * a sale paid by mail (run_marketplace_write's purchase, AOC_MARKETPLACE_PROCEEDS=mail): the buyer's store_with_money with the
//     listing's take, insert_sale (paid_by 2) and the sold mail naming it -- one commit, the seller's purse untouched; a second
//     mail naming the same sale fails 23505 and rolls the whole purchase back.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it (CI does). It works in a database of its own
// (aoc::test::OwnDatabase).
#include "tests/pg_test_schema.h"
#include "features/mail/storage/mail_store.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "features/plots/storage/node_plot_store.h"
#include "net/character/character_persistence.h"
#include "net/world_state/world_state.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;  // the Copper CurrencyDef
constexpr uint64_t kOak = 0x63484c5856bcULL;         // Oak Wood
constexpr int64_t kNode = 0x62d024b45678LL;
constexpr int64_t kNowMs = 1'790'000'000'000LL;
constexpr int64_t kThirtyDays = 2'592'000'000LL;
constexpr double kNow = 1'790'000'000.0;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance oak(uint64_t n, uint32_t quantity) { return ItemInstance{id_of(n), {kOak, 0}, ItemCreationState{1, 100.0f, 777}, quantity}; }

MailRow mail_of(uint64_t n, const std::string& character, uint64_t copper, std::vector<MailItemRow> items = {}) {
    MailRow out;
    out.id = id_of(n);
    out.character = character;
    out.sender = "System";
    out.title = "Test mail";
    out.body = "A body.";
    out.issued_ms = kNowMs;
    out.expires_ms = kNowMs + kThirtyDays;
    out.copper = copper;
    out.items = std::move(items);
    return out;
}

bool refused_gone(const std::function<void()>& run) {
    try {
        run();
    } catch (const MailRefused& refused) {
        return refused.reason() == MailRefused::Reason::Gone;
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

bool throws(const std::function<void()>& run) {
    try {
        run();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_mail_stored_steps: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_mail_stored_steps");
        Database database(owned.url());
        check(apply_schema(database) >= 111, "migration 111 is applied");
        const std::string anna = "mail-anna", bert = "mail-bert";

        CharacterStore character_store(database);
        for (const auto& id : {anna, bert}) {
            CharacterRecord record;
            record.id = id;
            record.name = id;
            record.world_id = "na-east-live-01";
            record.class_name = "Fighter";
            record.race_name = "Kaelar";
            record.gender_name = "Male";
            record.archetype_id = 0x5429e69540ee0138ULL;
            record.level = 10;
            character_store.save(record);
        }
        WalletStore wallets(database);
        wallets.adjust(bert, kCopper, 10'000, aoc::test::kSeedMoney);  // the buyer's purse
        aoc::net::world_state::WorldState world(character_store);
        check(world.login("conn-a", anna) && world.login("conn-b", bert), "both log in");
        aoc::net::CharacterPersistence stored(database, world, character_store);
        stored.restore(anna);
        stored.restore(bert);
        check(stored.wallet_restored(anna) && stored.wallet_restored(bert), "both wallets were read");

        PostgresInventoryRepository repository(database);
        std::map<std::string, std::vector<StartingItem>> starter_records{
            {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
        StartingEquipmentCatalog catalog(starter_records);
        catalog.allow_item(ItemVariant{kOak, 0});
        const auto bags = [&](const std::string& who) { return InventorySession(catalog, repository, who, "Fighter", 10); };
        for (const auto& id : {anna, bert}) {
            uint64_t serial = id == anna ? 0x1000 : 0x2000;
            auto first = bags(id);
            check(first.grant_starting_equipment([&] { return id_of(++serial); }), "the starting grant");
        }
        const auto scalar = [&](const std::string& sql) {
            const auto rows = database.session().exec(sql);
            return rows.empty() || rows.null(0, 0) ? int64_t{-1} : rows.integer(0, 0);
        };
        const auto stored_copper = [&](const std::string& who) { return wallets.adjust(who, kCopper, 0, aoc::test::kSeedMoney); };
        const auto memory_copper = [&](const std::string& who) -> uint64_t {
            const auto character = world.find(who);
            return character && character->currencies.count(kCopper) ? character->currencies.at(kCopper) : 0;
        };
        MailStore mails(database);
        mails.probe();

        // ---- a claim with items and money: ONE commit (mail.inl mail_store_claim) ----
        const auto parcel = mail_of(0xA1, anna, 250, {{0, oak(0x31, 5)}, {1, oak(0x32, 3)}});
        {
            auto session = database.session();
            Transaction transaction(session);
            MailStore::insert(session, parcel);
            transaction.commit();
        }
        using Seen = std::tuple<std::optional<InventorySnapshot>, int64_t, uint64_t, std::optional<MailRow>, int64_t>;
        const auto seen = [&]() -> Seen {
            return {repository.load(anna), stored_copper(anna), memory_copper(anna), mails.mail(anna, parcel.id),
                    scalar("select count(*) from item.instances where location = 'item.mail_items'")};
        };
        // GameServer::mail_store_claim's composition: the grant under new ids, the purse's adjust and the mail's guarded takes.
        const auto claim = [&](const std::vector<MailItemRow>& items, const std::vector<InventorySession::Grant>& grants,
                               uint64_t copper, bool save_goods = true) {
            uint32_t flags = 0;
            // As mail_store_claim: each granted instance is made from the attachment it came with (items[i] -> grants[i]).
            aoc::storage::pg::ItemTag tag{aoc::storage::pg::ItemReason::MailClaim};
            for (size_t i = 0; i < items.size() && i < grants.size(); ++i) tag.from.emplace(grants[i].item.id, items[i].item.id);
            repository.with_reason(tag, [&] {
                std::vector<aoc::net::CharacterPersistence::MoneyChange> money;
                if (copper) money.push_back({kCopper, static_cast<int64_t>(copper), {MoneyReason::MailClaim}});
                stored.store_with_money(
                    repository, anna, money,
                    [&] {
                        if (save_goods) bags(anna).take_and_grant({}, grants);
                    },
                    [&](Session& session) {
                        MailStore::take_items(session, anna, parcel.id, items, kNowMs + 1);
                        if (copper && MailStore::take_copper(session, anna, parcel.id) != copper)
                            throw MailRefused(MailRefused::Reason::Gone, "the mail's money is not what the claim was planned on");
                        flags = MailStore::mark_claimed_if_done(session, parcel.id);
                    });
            });
            return flags;
        };
        const auto grant = [](uint32_t slot, ItemInstance item) {
            InventorySession::Grant g;
            g.slot = slot;
            g.item = std::move(item);
            return g;
        };
        const auto read = mails.mail(anna, parcel.id);
        check(read && read->items.size() == 2, "the parcel is stored with its two items");
        const auto attached = read->items;
        const auto nothing_moved = [&](const std::string& what, const std::function<void()>& attempt) {
            const auto before = seen();
            check(throws(attempt), what + ": the claim must be refused");
            check(seen() == before, what + ": the bags, the stored and the remembered wallet and the mail must be as they were");
        };

        // The items do not fit: the bag change throws (grant_all's NoRoom), so nothing is stored -- not the money either.
        {
            auto blocker = bags(anna);
            blocker.grant_item(0, oak(0x40, 1));  // slot 0 taken
        }
        nothing_moved("the bags are full", [&] { claim(attached, {grant(0, oak(0x51, 5)), grant(1, oak(0x52, 3))}, 250); });
        // An inventory change that saves nothing cannot carry the mail's takes (with_companion refuses it).
        nothing_moved("the bag change saved nothing", [&] { claim(attached, {}, 250, false); });
        std::cout << "  [ok] a claim that cannot be stored whole stores nothing: no item, no money, the mail as it was\n";

        // The claim: both items under new ids into free slots, the money, the CLAIMED bit -- one commit, memory after it.
        const auto flags = claim(attached, {grant(2, oak(0x51, 5)), grant(3, oak(0x52, 3))}, 250);
        {
            const auto [inventory, wallet, memory, mail, live] = seen();
            check(flags == kMailClaimed, "nothing left: the mail is CLAIMED");
            check(wallet == 250 && memory == 250, "the money is stored and the wallet adopted it");
            check(inventory->backpack.at(2).id == id_of(0x51) && inventory->backpack.at(3).id == id_of(0x52) &&
                      inventory->backpack.at(2).quantity == 5 && inventory->backpack.at(3).quantity == 3,
                  "the items are in the bags under their new ids");
            check(mail && mail->copper_claimed && (mail->flags & kMailClaimed) && mail->items.size() == 2 &&
                      mail->items[0].claimed && mail->items[1].claimed && mail->items[0].item.id == id_of(0x31),
                  "the mail shows both slots claimed, at their indices");
            check(live == 0, "no attachment is a live instance any more");
            const auto made_from = [&](uint64_t instance) {
                return database.session().exec("select coalesce(string_agg(coalesce(from_instance, '-'), ','), 'no row') from item.ledger_entries"
                                               " where instance_id = $1 and reason = 'mail_claim'", {id_of(instance)}).text(0, 0);
            };
            check(made_from(0x51) == id_of(0x31) && made_from(0x52) == id_of(0x32),
                  "the ledger books each claimed item as made from its attachment: " + made_from(0x51) + " / " + made_from(0x52));
            check(scalar("select count(*) from item.instances where instance_id in ('" + id_of(0x31) + "','" + id_of(0x32) + "')") == 0,
                  "the attachments' old ids are gone from the registry");
        }
        // A second run of the same claim finds nothing: refused as Gone, nothing moved.
        {
            const auto before = seen();
            check(refused_gone([&] { claim(attached, {grant(4, oak(0x61, 5)), grant(5, oak(0x62, 3))}, 250); }),
                  "the second claim is refused as Gone");
            check(seen() == before, "a second claim moves nothing");
        }
        std::cout << "  [ok] a claim with items and money is one commit; a second claim is refused as Gone and moves nothing\n";

        // The full bag's fallback: the money alone, in a transaction of its own; the items stay on the mail.
        {
            const auto boxed = mail_of(0xA2, anna, 40, {{0, oak(0x33, 2)}});
            auto session = database.session();
            Transaction transaction(session);
            MailStore::insert(session, boxed);
            transaction.commit();
            const auto money = mails.claim_copper(anna, boxed.id, kCopper);
            check(money.copper == 40 && money.balance == 290 && money.flags == 0, "the money alone; the mail still holds its item");
            stored.apply_adjusted(anna, kCopper, money.balance);
            check(memory_copper(anna) == 290 && stored_copper(anna) == 290, "the purse adopts the stored balance");
            const auto left = mails.mail(anna, boxed.id);
            check(left && left->copper_claimed && left->items.size() == 1 && !left->items[0].claimed && left->holds_unclaimed,
                  "the item stays on the mail, claimable");
            check(refused_gone([&] { mails.claim_copper(anna, boxed.id, kCopper); }), "the money cannot be claimed twice");
        }
        std::cout << "  [ok] the money alone is its own transaction; the items stay\n";

        // ---- an expired listing comes back by mail (marketplace.inl marketplace_return_expired, a worker-thread step) ----
        MarketplaceListingRow listing;
        listing.id = id_of(0xB1);
        listing.node = kNode;
        listing.seller = anna;
        listing.item = oak(0x71, 4);
        listing.item_name = "Oak Wood";
        listing.price = 100;
        listing.issued_at = kNow;
        listing.expires_at = kNow + 259200.0;
        {
            auto session = database.session();
            Transaction transaction(session);
            MarketplaceStore::insert_listing(session, listing);
            transaction.commit();
        }
        const auto return_by_mail = [&](double now, uint64_t mail_id) {
            auto session = database.session();
            Transaction transaction(session);
            const auto taken = MarketplaceStore::take_expired(session, listing.id, now);
            auto back = mail_of(mail_id, taken.seller, 0, {{0, taken.item}});
            back.title = "Marketplace listing expired at Winstead";
            back.kind = MailKind::MarketplaceReturn;
            back.listing_id = listing.id;
            MailStore::insert(session, back);
            transaction.commit();
            return taken;
        };
        const auto listings = [&] { return scalar("select count(*) from node.marketplace_listings where id = '" + listing.id + "'"); };
        check(refused_gone([&] { return_by_mail(kNow + 100.0, 0xA3); }), "a listing not yet due is refused");
        check(listings() == 1 && !mails.mail(anna, id_of(0xA3)), "nothing is taken and nothing is mailed before the expiry");
        const auto taken = return_by_mail(kNow + 259200.0, 0xA3);
        check(taken.item == listing.item && taken.seller_name == anna, "the listing comes back as it was, with its seller's name");
        check(listings() == 0, "the listing is gone");
        {
            const auto back = mails.mail(anna, id_of(0xA3));
            check(back && back->kind == MailKind::MarketplaceReturn && back->listing_id == listing.id && back->items.size() == 1 &&
                      back->items[0].item == listing.item,
                  "the mail holds the escrowed item under the same instance id");
            check(scalar("select count(*) from item.instances where instance_id = '" + listing.item.id +
                         "' and location = 'item.mail_items'") == 1 &&
                      scalar("select count(*) from item.instances where instance_id = '" + listing.item.id + "'") == 1,
                  "the instance is registered once, under item.mail_items");
        }
        check(refused_gone([&] { return_by_mail(kNow + 259200.0, 0xA4); }), "a listing already returned is refused");
        check(!mails.mail(anna, id_of(0xA4)), "and nothing is mailed twice");
        std::cout << "  [ok] an expired listing comes back by mail in one transaction under the same id; early or twice is refused\n";

        // ---- a sale paid by mail (marketplace_write.cpp run_marketplace_write's purchase, proceeds = mail) ----
        MarketplaceListingRow wood = listing;
        wood.id = id_of(0xB2);
        wood.item = oak(0x72, 5);
        wood.expires_at = kNow + 259200.0;
        {
            auto session = database.session();
            Transaction transaction(session);
            MarketplaceStore::insert_listing(session, wood);
            transaction.commit();
        }
        const auto sales = [&] { return scalar("select count(*) from economy.marketplace_sales where listing_id = '" + wood.id + "'"); };
        const auto left_of = [&] { return scalar("select quantity from node.marketplace_listings where id = '" + wood.id + "'"); };
        std::optional<int64_t> sale_named;  // a mail naming an earlier sale instead of its own (the duplicate guard's case)
        const auto buy = [&](uint32_t quantity, uint32_t slot, uint64_t new_item, uint64_t mail_id) {
            const uint64_t subtotal = quantity * wood.price, tax = 10;
            int64_t sale_id = 0;
            repository.with_reason({aoc::storage::pg::ItemReason::MarketplaceBuy}, [&] {
                stored.store_with_money(
                    repository, bert, {{kCopper, -static_cast<int64_t>(subtotal + tax), {MoneyReason::MarketplaceBuy, PartyKind::Character, wood.seller}}},
                    [&] { bags(bert).take_and_grant({}, {grant(slot, oak(new_item, quantity))}); },
                    [&](Session& session) {
                        MarketplaceStore::take(session, wood.id, wood.node, static_cast<int32_t>(quantity), kNow + 10.0);
                        MarketplaceSaleRow sale{wood.id, wood.node, wood.seller, bert, kOak, wood.item_name,
                                                static_cast<int32_t>(quantity), wood.price, tax, kNow + 10.0, true, 2};
                        sale_id = MarketplaceStore::insert_sale(session, sale);
                        auto sold = mail_of(mail_id, wood.seller, subtotal);
                        sold.title = "Marketplace item sold at Winstead";
                        sold.kind = MailKind::MarketplaceSale;
                        sold.marketplace_sale = sale_named ? *sale_named : sale_id;
                        MailStore::insert(session, sold);  // the seller's, online or offline
                    });
            });
            return sale_id;
        };
        const int64_t seller_before = stored_copper(anna);
        const auto sale_id = buy(2, 0, 0x81, 0xA5);
        check(stored_copper(bert) == 10'000 - 210 && memory_copper(bert) == uint64_t{10'000 - 210}, "the buyer paid subtotal + tax");
        check(stored_copper(anna) == seller_before, "the seller's purse is not paid at the sale: the mail is");
        check(left_of() == 3 && sales() == 1, "the listing's quantity is taken and one sale row is stored");
        check(scalar("select paid_by from economy.marketplace_sales where id = " + std::to_string(sale_id)) == 2 &&
                  scalar("select count(*) from economy.marketplace_sales where id = " + std::to_string(sale_id) +
                         " and paid_at is not null") == 1,
              "the sale is stored paid, by mail (paid_by 2)");
        {
            const auto sold = mails.mail(anna, id_of(0xA5));
            check(sold && sold->kind == MailKind::MarketplaceSale && sold->marketplace_sale == sale_id && sold->copper == 200 &&
                      !sold->copper_claimed,
                  "the sold mail holds the subtotal and names its sale");
        }
        check(mails.owed_sales(100).empty(), "a sale paid by mail is not owed");
        // A second mail naming the same sale: 23505, and the whole purchase rolls back.
        {
            const auto bags_before = repository.load(bert);
            const auto paid_before = stored_copper(bert);
            sale_named = sale_id;
            check(throws_with([&] { buy(1, 1, 0x82, 0xA6); }, "23505"), "a second mail of one sale is refused");
            sale_named.reset();
            check(repository.load(bert) == bags_before && stored_copper(bert) == paid_before &&
                      memory_copper(bert) == static_cast<uint64_t>(paid_before),
                  "the buyer keeps its coin and gets no item");
            check(left_of() == 3 && sales() == 1 && !mails.mail(anna, id_of(0xA6)), "the listing, the sales and the mails are as they were");
        }
        // The seller claims the sold mail's money alone (mail.inl's money-only claim).
        {
            const auto money = mails.claim_copper(anna, id_of(0xA5), kCopper);
            check(money.copper == 200 && money.balance == seller_before + 200 && money.flags == kMailClaimed,
                  "the seller is paid by claiming the mail");
        }
        std::cout << "  [ok] a sale paid by mail stores the sale (paid_by 2) and its mail with the purchase; a second mail of it "
                     "rolls the purchase back\n";

        // ---- the ledger of that purchase and of a sale paid into the purse (marketplace_store_purchase, pay_now): three legs, one transfer ----
        {
            const auto legs = [&](const std::string& reason) {
                return scalar("select count(*) from economy.money_ledger where reason = '" + reason + "'");
            };
            check(legs("marketplace_buy") == 1, "the mailed sale booked the buyer's coin once (the refused second one rolled back)");
            check(scalar("select count(*) from economy.money_ledger where reason = 'marketplace_buy' and holder = '" + bert +
                         "' and party_kind = 'character' and party = '" + anna + "' and delta = -210") == 1 &&
                      scalar("select count(*) from economy.money_ledger where reason = 'mail_claim' and holder = '" + anna +
                             "' and party_kind = 'system' and delta = 200") == 1,
                  "the buyer's leg names the seller, the claim's leg names nobody");
            constexpr int64_t kTreasury = 0x5429e82cbafb002eLL;
            repository.with_reason({aoc::storage::pg::ItemReason::MarketplaceBuy}, [&] {
                stored.store_with_money(
                    repository, bert, {{kCopper, -105, {MoneyReason::MarketplaceBuy, PartyKind::Character, anna}}},
                    [&] { bags(bert).take_and_grant({}, {grant(5, oak(0x90, 1))}); },
                    [&](Session& session) {
                        WalletStore::adjust(session, anna, kCopper, 100, {MoneyReason::MarketplaceSale, PartyKind::Character, bert});
                        NodePlotStore::credit_copper(session, kTreasury, 5, {MoneyReason::MarketplaceTax, PartyKind::Character, bert});
                    });
            });
            check(scalar("select count(distinct transfer) from economy.money_ledger where reason in ('marketplace_buy', 'marketplace_sale', 'marketplace_tax')"
                         " and delta in (-105, 100, 5)") == 1 &&
                      scalar("select count(*) from economy.money_ledger where reason in ('marketplace_sale', 'marketplace_tax') and party = '" + bert + "'") == 2,
                  "the buyer, the seller and the treasury are three legs of one transfer, the seller and the treasury naming the buyer");
        }
        std::cout << "  [ok] the purchase's legs are one transfer in the money ledger\n";

        std::cout << "test_mail_stored_steps: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_mail_stored_steps: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
