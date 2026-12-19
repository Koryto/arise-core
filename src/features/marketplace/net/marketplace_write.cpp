#include "features/marketplace/net/marketplace_write.h"

#include "features/plots/storage/node_plot_store.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"

#include <spdlog/spdlog.h>

#include <chrono>
#include <exception>
#include <stdexcept>

namespace aoc::marketplace {

namespace {

using aoc::storage::pg::DatabaseError;
using Outcome = MarketplaceWriteOutcome;

enum class Phase { Statements, Commit };

Outcome classify(const std::exception& error, Phase phase) {
    const auto* database = dynamic_cast<const DatabaseError*>(&error);
    if (phase == Phase::Commit) {
        // A refusal with a SQLSTATE of its own (a deferred key) rolled back; anything else does not say.
        return database && !database->connection_gone() ? Outcome::Failed : Outcome::Doubt;
    }
    if (dynamic_cast<const aoc::storage::pg::MarketplaceRefused*>(&error)) return Outcome::Gone;
    if (database) {
        if (database->is(aoc::storage::pg::kStaleRevision)) return Outcome::Stale;
        if (database->is(aoc::storage::pg::kInsufficientFunds)) return Outcome::NoFunds;
        // A dropped transaction is rolled back by the server; 57014 (a statement over its timeout) is class 57, so connection_gone() has it.
        if (database->connection_gone()) return Outcome::Maintenance;
    }
    return Outcome::Failed;
}

// What the job does, for the log: the steps it carries, in the order they run.
std::string job_kind(const MarketplaceWriteJob& job) {
    std::string kind;
    const auto add = [&kind](bool present, const char* name) {
        if (!present) return;
        if (!kind.empty()) kind += '+';
        kind += name;
    };
    add(job.storefront.has_value(), "storefront");
    add(job.insert.has_value(), "insert");
    add(job.take.has_value(), "take");
    add(job.removal.has_value(), "remove");
    add(job.description.has_value(), "description");
    add(job.sale.has_value(), "sale");
    add(job.mail.has_value(), "mail");
    if (kind.empty()) kind = "bags";
    return kind;
}

const char* outcome_name(Outcome outcome) {
    switch (outcome) {
        case Outcome::Done: return "Done";
        case Outcome::Stale: return "Stale";
        case Outcome::NoFunds: return "NoFunds";
        case Outcome::Gone: return "Gone";
        case Outcome::Failed: return "Failed";
        case Outcome::Maintenance: return "Maintenance";
        case Outcome::Doubt: return "Doubt";
    }
    return "?";
}

}  // namespace

MarketplaceWriteResult run_marketplace_write(aoc::storage::pg::Database& database, const MarketplaceWriteJob& job,
                                             std::chrono::milliseconds statement_timeout) {
    using namespace aoc::storage::pg;
    const auto started = std::chrono::steady_clock::now();
    MarketplaceWriteResult result;
    Phase phase = Phase::Statements;
    try {
        {
            auto session = database.session();
            MarketplaceStoreReads::arm_statement_timeout(session, statement_timeout);
            Transaction transaction(session);
            if (job.inventory)
                result.bag_revision = aoc::items::PostgresInventoryRepository::store_staged(session, *job.inventory, job.reason);
            if (job.delta != 0)
                result.buyer_balance = WalletStore::adjust(session, job.character, job.currency, job.delta, job.delta_tag.value());
            if (job.storefront)
                MarketplaceStore::ensure_storefront(session, job.storefront->node, job.storefront->character,
                                                    job.storefront->description, job.storefront->issued_at);
            if (job.insert) MarketplaceStore::insert_listing(session, *job.insert);
            if (job.take) MarketplaceStore::take(session, job.take->listing, job.take->node, job.take->quantity, job.take->now);
            if (job.removal)
                MarketplaceStore::remove(session, job.removal->listing, job.removal->node, job.removal->seller,
                                         job.removal->quantity);
            if (job.description)
                MarketplaceStore::set_description(session, job.description->node, job.description->character,
                                                  job.description->description, job.description->issued_at);
            if (job.pay_seller != 0)
                result.seller_balance = WalletStore::adjust(session, job.seller, job.currency, job.pay_seller,
                                                            {MoneyReason::MarketplaceSale, PartyKind::Character, job.character});
            if (job.credited > 0)
                result.treasury = NodePlotStore::credit_copper(session, job.node, job.credited,
                                                               {MoneyReason::MarketplaceTax, PartyKind::Character, job.character});
            if (job.sale) result.sale_id = MarketplaceStore::insert_sale(session, *job.sale);
            if (job.mail) {
                auto mail = *job.mail;
                mail.marketplace_sale = result.sale_id;
                MailStore::insert(session, mail);
            }
            phase = Phase::Commit;
            transaction.commit();
        }
        // The session is back in the pool (it holds one connection); the unread count is the first read after the commit. The COMMIT
        // returned, so the step is stored whatever this read does: one that fails leaves the step Done with no count (the seller's pip is
        // skipped), never Doubt about a commit that is certain.
        if (job.mail) {
            try {
                result.unread = MailStore(database).unread(job.mail->character);
            } catch (const std::exception& error) {
                spdlog::warn("[Marketplace] The unread mail count of {} could not be read after the commit ({}); the step is stored, the count is not sent",
                             job.mail->character, error.what());
            }
        }
        result.outcome = Outcome::Done;
    } catch (const std::exception& error) {
        result.what = error.what();
        if (const auto* database_error = dynamic_cast<const DatabaseError*>(&error)) result.sqlstate = database_error->sqlstate();
        result.outcome = classify(error, phase);
        // Nothing of a failed step is a value to adopt.
        result.bag_revision.reset();
        result.buyer_balance.reset();
        result.seller_balance.reset();
        result.treasury.reset();
        result.sale_id.reset();
        result.unread.reset();
    }
    const auto worker_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    spdlog::info("[Marketplace] write {} {}: {} ms in the worker (the transaction only, not the queue wait)", job_kind(job),
                 outcome_name(result.outcome), worker_ms);
    return result;
}

}  // namespace aoc::marketplace
