// Where GameServer joins the settlement marketplace's closing rule to the world (docs/marketplace.md "When the Manager goes"): the two places
// that tell the Marketplace a node changed, what the relay answers the rule with, the one transaction a closed market's listing goes back in,
// and the setting that turns the rule on. test_marketplace drives the rule through a fake sink and test_plot_actors the stood level; neither can
// see GameServer, which is not a unit (it needs a database), so its source is read through AOC_REPO_ROOT and the statements are pinned, as
// test_class_pass_pins and test_player_trade_call_sites do. Links nothing, needs no database.
//
//   1. Marketplace::node_changed is called from both places a node's level or plots change -- NodePlots' subscription (start()) and
//      NodeLevelRelay::level_changed -- each AFTER plot_actors_->node_changed: the rule asks the plot actors whether a Manager stands there,
//      and they must have stood the node again first. Two calls, no third.
//   2. manager_stands answers nullopt on every state that is not known, each BEFORE the plot actors are asked npcs_at (which is empty alike
//      for a node with no Manager and for one never stood, or stood at Wilderness before the table loaded): no plot actors, the levels not
//      loaded, the node not stood at the level the table holds now. The guard's any_manager_stands asks the same per node and says nullopt
//      when one is unknown and none has a Manager. node_level is never 0 for "not known".
//   3. There is ONE Manager test (marketplace_manager_of): F, `!market open` and the closing rule all ask it.
//   4. A closed market's listing goes back in ONE transaction with the closed texts: take_closed, the mail with closed_title and
//      closed_body, the insert and the commit in that order in the function the expired return shares (no second copy of the transaction).
//   5. settings.return_closed = mail_available(): the rule is on with the mail, and does not follow AOC_MARKETPLACE_EXPIRED.
//
//   6. The guard on `!nodelevel <node> 0` (NodeLevelRelay::market_listings_at) asks for a count only where a fall touches the listings: no Marketplace,
//      or one that does nothing at a fall (Marketplace::acts_on_fall, which follows settings.return_closed, so AOC_MARKETPLACE=off or the mail off),
//      answers 0 BEFORE any database read. A guard that counted the table anyway refused falls whose listings stay where they are.
#include "source_pins.h"

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

using source_pins::between;
using source_pins::has;
using source_pins::in_order;
using source_pins::occurrences;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

namespace {

constexpr auto npos = std::string::npos;

// Each of `needles` stands in `chunk` once, in the order given.
void expect_in_order(const std::string& chunk, std::initializer_list<const char*> needles, const std::string& rule) {
    std::size_t at = 0;
    for (const char* needle : needles) {
        pin(occurrences(chunk, needle) == 1, rule + ": `" + needle + "` stands once");
        const auto found = chunk.find(needle);
        pin(found >= at, rule + ": `" + needle + "` stands after the one before it");
        at = found;
    }
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    // develop's splits (69fd7a31a, bdf47c4c9): the relay's declarations and the Manager test stay in marketplace.inl; the members' bodies
    // and the relay's are marketplace.cpp's.
    const auto glue_inl = without_comments(read_source(root / "src/net/game_server/marketplace.inl"));
    const auto glue_cpp = without_comments(read_source(root / "src/net/game_server/marketplace.cpp"));
    const auto glue = glue_inl + "\n" + glue_cpp;
    const auto commands = without_comments(read_source(root / "src/net/game_server/marketplace_commands.inl"));

    // ---- 1. The two calls, each after the plot actors ----
    {
        const auto subscription = squash(between(server, "node_plots_->subscribe([this](int64_t node) {", "});", "pin 1: NodePlots' subscription"));
        pin(occurrences(subscription, "plot_actors_->node_changed(node);") == 1 && occurrences(subscription, "if (marketplace_) marketplace_->node_changed(node);") == 1,
            "pin 1: NodePlots' subscription tells the plot actors and then, guarded by `if (marketplace_)`, the Marketplace that the node changed, once each, as code");
        pin(in_order(subscription, "plot_actors_->node_changed(node);", "if (marketplace_) marketplace_->node_changed(node);"),
            "pin 1: NodePlots' subscription tells the Marketplace AFTER the plot actors stood the node again: manager_stands asks what they stand");
        const auto level = squash(between(server, "void GameServer::NodeLevelRelay::level_changed(", "std::string GameServer::NodeLevelRelay::settlement_note(",
                                          "pin 1: NodeLevelRelay::level_changed"));
        pin(occurrences(level, "if (server.plot_actors_) server.plot_actors_->node_changed(node_guid);") == 1 &&
                occurrences(level, "if (server.marketplace_) server.marketplace_->node_changed(node_guid);") == 1,
            "pin 1: NodeLevelRelay::level_changed tells the plot actors and then, guarded by `if (server.marketplace_)`, the Marketplace that the node changed, once each, as code");
        pin(in_order(level, "server.plot_actors_->node_changed(node_guid);", "server.marketplace_->node_changed(node_guid);"),
            "pin 1: NodeLevelRelay::level_changed tells the Marketplace AFTER the plot actors stood the node again");
        pin(occurrences(server, "marketplace_->node_changed(") == 2,
            "pin 1: exactly two places tell the Marketplace a node changed: a third is a place whose lock and thread nobody checked");
        pin(!has(glue, "marketplace_->node_changed(") && !has(commands, "marketplace_->node_changed("),
            "pin 1: the Marketplace glue and its commands do not tell the Marketplace a node changed: only the two places GameServer's plots and levels change through do");
    }
    std::cout << "  [ok] Marketplace::node_changed from NodePlots' subscription and NodeLevelRelay::level_changed, each after plot_actors_->node_changed, and nowhere else\n";

    // ---- 2. What the relay answers the rule with ----
    {
        const auto stands = squash(between(glue_cpp, "std::optional<bool> GameServer::marketplace_manager_stands(int64_t node) {", "std::optional<bool> GameServer::marketplace_any_manager_stands() {",
                                           "pin 2: marketplace_manager_stands"));
        pin(occurrences(stands, "npcs_at(") == 1, "pin 2: marketplace_manager_stands asks the plot actors npcs_at once");
        const auto asks = stands.find("npcs_at(");
        const char* const unknowns[] = {"if (!plot_actors_ || !node_levels_.levels_loaded()) return std::nullopt;",
                                        "const auto stood = plot_actors_->stood_level(node);",
                                        "if (!stood || *stood != node_levels_.level_if_loaded(node)) return std::nullopt;"};
        for (const char* unknown : unknowns) {
            pin(occurrences(stands, unknown) == 1 && stands.find(unknown) < asks,
                std::string("pin 2: marketplace_manager_stands settles `") + unknown + "` BEFORE it asks npcs_at: an empty answer for a node not stood at the table's level is not \"no Manager\"");
        }
        pin(in_order(stands, unknowns[0], unknowns[1]) && in_order(stands, unknowns[1], unknowns[2]),
            "pin 2: marketplace_manager_stands checks the plot actors and the levels, then the stood level, then the level it was stood at");
        pin(has(stands, "for (const auto& npc : plot_actors_->npcs_at(node)) if (marketplace_manager_of(npc.spawn_record)) return true; return false; }"),
            "pin 2: marketplace_manager_stands answers true for a node where one NPC is a Manager (the one Manager test), false when none is");

        const auto any = squash(between(glue_cpp, "std::optional<bool> GameServer::marketplace_any_manager_stands() {", "return false;", "pin 2: marketplace_any_manager_stands"));
        expect_in_order(any,
                        {"if (!plot_actors_ || !node_levels_.levels_loaded()) return std::nullopt;",
                         "const auto stands = marketplace_manager_stands(node);",
                         "if (stands && *stands) return true;",
                         "unknown = unknown || !stands;",
                         "if (unknown) return std::nullopt;"},
                        "pin 2: marketplace_any_manager_stands");
        pin(!has(any, "npcs_at("), "pin 2: marketplace_any_manager_stands asks each node through marketplace_manager_stands, never the plot actors directly");

        const auto relay = squash(glue_cpp);  // the relay's bodies (bdf47c4c9 moved them out of the struct)
        pin(has(relay, "std::optional<bool> GameServer::MarketplaceRelay::manager_stands(int64_t node) { return server.marketplace_manager_stands(node); }"),
            "pin 2: the relay's manager_stands is marketplace_manager_stands");
        pin(has(relay, "std::optional<bool> GameServer::MarketplaceRelay::any_manager_stands() { return server.marketplace_any_manager_stands(); }"),
            "pin 2: the relay's any_manager_stands is marketplace_any_manager_stands");
        pin(has(relay, "std::optional<uint8_t> GameServer::MarketplaceRelay::node_level(int64_t node) { if (!server.node_levels_.levels_loaded() || !server.city_node_catalog().record(node)) return std::nullopt; "
                       "return server.node_levels_.level_if_loaded(node); }"),
            "pin 2: the relay's node_level is nullopt, never 0, while the levels are not loaded and for a node the city node catalog does not know");
        pin(has(relay, "std::vector<std::pair<int64_t, int32_t>> GameServer::MarketplaceRelay::listing_nodes() { auto session = server.marketplace_reads_->database().session(); "
                       "return aoc::storage::pg::MarketplaceStore::listing_nodes(session); }"),
            "pin 2: the relay's listing_nodes is one MarketplaceStore::listing_nodes on the reads' own connection, as the worker's other reads");
        pin(has(relay, "std::vector<aoc::net::MarketplaceListing> GameServer::MarketplaceRelay::listings_at(int64_t node) { auto session = server.marketplace_reads_->database().session(); "
                       "return aoc::storage::pg::MarketplaceStore::listings_at(session, node); }"),
            "pin 2: the relay's listings_at is one MarketplaceStore::listings_at on the reads' own connection");
        pin(has(relay, "return server.marketplace_return_closed(listing, node_name);"), "pin 2: the relay's return_closed is marketplace_return_closed");
    }
    std::cout << "  [ok] manager_stands: nullopt for no plot actors, unloaded levels and a node not stood at the table's level, each before npcs_at; any_manager_stands and node_level likewise\n";

    // ---- 3. One Manager test ----
    {
        pin(occurrences(glue, "kMarketplaceWindowPid") == 1 && occurrences(commands, "kMarketplaceWindowPid") == 0,
            "pin 3: the marketplace's window input is named once in the glue, in marketplace_manager_of: F, `!market open` and the closing rule ask it, none tests the ICD by itself");
        pin(has(squash(between(glue_inl, "MarketplaceManagerNpc marketplace_manager_of(uint64_t spawn_record) {", "struct MarketplaceRelay final", "pin 3: marketplace_manager_of")),
                "input_with(aoc::marketplace::kMarketplaceWindowPid)"),
            "pin 3: marketplace_manager_of tests the ICD's input for the marketplace window");
        const auto interact = squash(between(glue_cpp, "bool GameServer::handle_marketplace_interact(", "marketplace_->open(", "pin 3: handle_marketplace_interact"));
        pin(has(interact, "const auto manager = marketplace_manager_of(plot->spawn_record); if (!manager) return false;"),
            "pin 3: F on a plot NPC asks marketplace_manager_of, and it is not the Manager's when it says no");
        pin(has(commands, "marketplace_manager_of(npc.spawn_record)"), "pin 3: `!market open` finds the nearest Manager with marketplace_manager_of");
    }
    std::cout << "  [ok] one Manager test (marketplace_manager_of) for F, `!market open` and the closing rule\n";

    // ---- 4. A closed market's listing goes back in one transaction ----
    {
        const auto shared = squash(between(glue_cpp, "aoc::net::MarketplaceStored GameServer::marketplace_return_by_mail(", "aoc::net::MarketplaceStored GameServer::marketplace_return_expired(",
                                           "pin 4: marketplace_return_by_mail"));
        expect_in_order(shared,
                        {"if (!mail_available()) return Stored::Failed;",
                         "mail.kind = aoc::storage::pg::MailKind::MarketplaceReturn; mail.listing_id = listing.id;",
                         "aoc::storage::pg::Transaction transaction(session);",
                         "taken = kind.take(session);",
                         "mail.body = kind.body(",
                         "mail.items.push_back({0, taken.item});",
                         "aoc::storage::pg::MailStore::insert(session, mail);",
                         "transaction.commit();",
                         "catch (const aoc::storage::pg::MarketplaceRefused& refused)",
                         "return Stored::Gone;",
                         "catch (const std::exception& ex)",
                         "return Stored::Failed; } spdlog::info(",
                         "return Stored::Done;"},
                        "pin 4: marketplace_return_by_mail");
        pin(!has(shared, "if (!got)") && !has(shared, "std::optional"),
            "pin 4: a take that finds no row is Gone, the refusal the store throws (take_expired and take_closed alike): the shared return holds no test for a missing row");
        const auto store_cpp = without_comments(read_source(root / "src/features/marketplace/storage/marketplace_store.cpp"));
        const auto take_closed = squash(between(store_cpp, "MarketplaceListingRow MarketplaceStore::take_closed(", "\n}\n", "pin 4: take_closed"));
        pin(has(take_closed, "if (rows.empty()) throw MarketplaceRefused(MarketplaceRefused::Reason::Gone,") && !has(take_closed, "nullopt"),
            "pin 4: take_closed throws Gone for a listing that is not there, as take_expired does, and answers no nullopt");
        pin(occurrences(shared, "Transaction transaction(") == 1 && occurrences(glue, "Transaction transaction(") == 1,
            "pin 4: the marketplace glue holds ONE transaction of a return by mail, shared by the expired and the closed return: no second copy");

        const auto closed = squash(between(glue_cpp, "aoc::net::MarketplaceStored GameServer::marketplace_return_closed(", "std::optional<bool> GameServer::marketplace_manager_stands(", "pin 4: marketplace_return_closed"));
        pin(has(closed, "marketplace_return_by_mail(") && has(closed, "aoc::mail::closed_title(node)") && has(closed, "&aoc::mail::closed_body") &&
                has(closed, "aoc::storage::pg::MarketplaceStore::take_closed(session, listing.id, listing.node)"),
            "pin 4: marketplace_return_closed is the shared return with the closed title and body and take_closed at the listing's own node");
        pin(!has(closed, "expired") && !has(closed, "Transaction"),
            "pin 4: marketplace_return_closed holds no expired text or take and no transaction of its own");
        const auto expired = squash(between(glue_cpp, "aoc::net::MarketplaceStored GameServer::marketplace_return_expired(", "aoc::net::MarketplaceStored GameServer::marketplace_return_closed(",
                                            "pin 4: marketplace_return_expired"));
        pin(has(expired, "marketplace_return_by_mail(") && has(expired, "aoc::mail::expired_title(node)") && has(expired, "&aoc::mail::expired_body") &&
                has(expired, "aoc::storage::pg::MarketplaceStore::take_expired(session, listing.id, cutoff)") && !has(expired, "Transaction"),
            "pin 4: marketplace_return_expired is the shared return with the expired title and body and the sweep's cutoff");
    }
    std::cout << "  [ok] a closed market's listing: take_closed and the closed texts in the one transaction the expired return shares (Gone for no row, Failed for an error)\n";

    // ---- 5. The setting ----
    {
        const auto started = squash(between(glue_cpp, "void GameServer::marketplace_start() {", "marketplace_.emplace(marketplace_relay_, *marketplace_reads_, settings);", "pin 5: marketplace_start"));
        pin(occurrences(started, "settings.return_closed = mail_available();") == 1 && occurrences(started, "settings.return_closed") == 1,
            "pin 5: marketplace_start sets settings.return_closed = mail_available(), once and nowhere else before the component is made (the struct's default is false: a lost line closes nothing; "
            "the mail alone, not AOC_MARKETPLACE_EXPIRED, which is about EXPIRED listings)");
    }
    std::cout << "  [ok] marketplace_start: settings.return_closed = mail_available()\n";

    // ---- 6. The guard asks only where a fall touches the listings ----
    {
        const auto answer = squash(between(server, "std::optional<size_t> GameServer::NodeLevelRelay::market_listings_at(int64_t node) {", "\n}\n",
                                           "pin 6: NodeLevelRelay::market_listings_at"));
        expect_in_order(answer,
                        {"if (!server.marketplace_ || !server.marketplace_->acts_on_fall()) return size_t{0};",
                         "server.config_.require_database().session()",
                         "aoc::storage::pg::MarketplaceStore::listing_nodes(session)"},
                        "pin 6: market_listings_at answers 0 where no Marketplace runs or it does nothing at a fall, before the database is read");
        pin(occurrences(server, "marketplace_->acts_on_fall()") == 1 && !has(glue, "acts_on_fall(") && !has(commands, "acts_on_fall("),
            "pin 6: exactly one place asks the Marketplace whether a fall touches its listings: the relay's count for the guard");
        const auto component = without_comments(read_source(root / "src/features/marketplace/net/marketplace.h"));
        pin(has(squash(component), "bool acts_on_fall() const { return settings_.return_closed; }"),
            "pin 6: acts_on_fall is settings_.return_closed, the one setting node_changed acts on (test_marketplace drives the answer against what a fall does)");
    }
    std::cout << "  [ok] NodeLevelRelay::market_listings_at: 0 before any database read where no Marketplace runs or it does nothing at a fall\n";

    std::cout << "test_marketplace_closure_pins: OK\n";
    return 0;
}
