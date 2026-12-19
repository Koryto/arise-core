// A game master's `!commission accept <row>` for a node-board row (features/commissions/net/gm_board_accept.h, docs/crafting.md):
// the five SAN Investigate commissions are offered by the Adventure board of two nodes, three levels up, eight rows to a 30 minute
// window; GmBoardAccept::resolve takes one off whatever the window lists. Against the shipped design/ files: each row resolves to its
// node's board, a window that does not list it exists and the book still accepts it, a player who is no game master and words that
// match nothing or several rows are refused, and commissions.inl calls the component (GameServer cannot run here).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/commissions/data/node_board_offers.h"
#include "features/commissions/net/gm_board_accept.h"
#include "tests/source_pins.h"
#include "world/commission_catalog.h"
#include "world/commission_state.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>
#include <variant>

using aoc::net::GmBoardAccept;
using aoc::world::CommissionBook;
using aoc::world::CommissionCatalog;
using aoc::world::NodeBoardOffers;

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto catalog = CommissionCatalog::load(root / "design" / "commissions.json");
    const auto offers = NodeBoardOffers::load(root / "design" / "node-board-offers.json");
    assert(!catalog.empty() && !offers.empty());

    for (const char* area : {"Apothecarium", "CultistOutpost", "GiantCave", "ObsidianJackal", "ThePrismarium"}) {
        const std::string name = std::string("zLegacy_COM_SAN_Investigate_") + area;
        const auto answer = GmBoardAccept::resolve(catalog, offers, name, true);
        const auto* taken = std::get_if<GmBoardAccept::Taken>(&answer);
        assert(taken && taken->commission && taken->commission->name == name);
        const auto& row = taken->site.row;
        // The board of the node and record that list it.
        const auto places = offers.placements(taken->commission->quest);
        assert(!places.empty() && row.node == places.front().node && row.definition == places.front().definition);
        assert(row.commissions.size() == 1 && row.commissions.front() == taken->commission->quest);
        // A window whose list lacks the row exists for that board (a level 4 node), and the book accepts all the same.
        bool off_list = false;
        for (int window = 0; window < 200 && !off_list; ++window) {
            const auto list = offers.list(row.definition, row.node, 4, std::nullopt, window * 1800.0);
            off_list = std::find(list.begin(), list.end(), taken->commission->quest) == list.end();
        }
        assert(off_list);
        CommissionBook book;
        assert(!book.accept_refusal(*taken->commission, taken->site.refresh));
        book.accept(*taken->commission, row, {1, 1, 1, 1}, {2, 2, 2, 2}, {3, 3, 3, 3}, 1000);
        assert(book.accept_refusal(*taken->commission, taken->site.refresh));   // held already
        assert(book.find_quest(taken->commission->quest));
    }
    // A title in part picks the one row, or is refused as several.
    const auto part = GmBoardAccept::resolve(catalog, offers, "Prismarium", true);
    assert(std::get_if<GmBoardAccept::Taken>(&part) || std::get<GmBoardAccept::Refused>(part).ambiguous);

    // Not a game master: refused, nothing taken.
    const auto player = GmBoardAccept::resolve(catalog, offers, "zLegacy_COM_SAN_Investigate_GiantCave", false);
    assert(std::get_if<GmBoardAccept::Refused>(&player) && !std::get<GmBoardAccept::Refused>(player).ambiguous);
    // Words no node-board row matches.
    const auto none = GmBoardAccept::resolve(catalog, offers, "no such commission", true);
    assert(std::get_if<GmBoardAccept::Refused>(&none));
    // Several rows: refused with the candidates named.
    const auto many = GmBoardAccept::resolve(catalog, offers, "SAN_Investigate", true);
    const auto* refused = std::get_if<GmBoardAccept::Refused>(&many);
    assert(refused && refused->ambiguous);
    for (const char* area : {"Apothecarium", "CultistOutpost", "GiantCave", "ObsidianJackal", "ThePrismarium"})
        assert(refused->text.find(area) != std::string::npos);

    // commissions.inl asks the component for a GM accept, and the ordinary 718 keeps its window check.
    const auto source = source_pins::without_comments(source_pins::read_source(root / "src/net/game_server/commissions.cpp"));
    // A row by biome has no node, so its Complete earns none, and no line says one did.
    source_pins::pin(source_pins::has(source, "(place || c->node != 0) && send_node_experience_callout("),
                     "no node, no node-experience line");
    source_pins::pin(source_pins::has(source, "GmBoardAccept::resolve(catalog, *node_board_offers_, in.join(1), true)"),
                    "!commission accept asks GmBoardAccept for a node board's row");
    const auto handler = source_pins::between(source, "void GameServer::handle_accept_commission(", "\n}", "the 718 accept");
    source_pins::pin(source_pins::has(handler, "is not on {}'s list for the window") && !source_pins::has(handler, "GmBoardAccept"),
                    "the 718 accept keeps its list check and knows no GM bypass");
    std::cout << "test_gm_board_accept: OK\n";
    return 0;
}
