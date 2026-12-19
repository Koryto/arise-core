#pragma once
// A game master's `!commission accept <row>` for a node-board row (docs/crafting.md, the Investigate commissions): the row
// is taken as if from the board of the node that lists it, with no window list and no distance. A node board lists a few
// rows per refresh window (NodeBoardOffers::list), so a tester would wait for the window that draws the row; this answers
// which row and which board the words name, and GameServer only accepts what comes back (accept_commission).
#include "features/commissions/data/node_board_offers.h"
#include "world/commission_catalog.h"

#include <string>
#include <variant>

namespace aoc::net {

class GmBoardAccept {
public:
    struct Taken {
        const aoc::world::Commission* commission = nullptr;
        /// The board the row is taken from: the first record and node NodeBoardOffers::placements names. Its refresh is
        /// infinite, as the Mayoral board's (no completion reaches it), so a tester may take a finished row again.
        aoc::world::CommissionBoardSite site;
    };
    /// What to tell the game master when no row is taken.
    struct Refused {
        std::string text;
        bool ambiguous = false;   // several rows match: the text lists them
    };
    /// `words` name a commission (CommissionCatalog::named: a quest id, a name or a title, whole or in part). Refused for a
    /// character who is not a game master, for words no node-board row matches (a row only a catalog board offers is the
    /// ordinary verb's), and for several rows (they are listed) unless one name matches exactly.
    static std::variant<Taken, Refused> resolve(const aoc::world::CommissionCatalog& catalog,
                                                const aoc::world::NodeBoardOffers& offers, const std::string& words,
                                                bool game_master);
};

}  // namespace aoc::net
