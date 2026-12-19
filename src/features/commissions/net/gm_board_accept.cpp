#include "features/commissions/net/gm_board_accept.h"

#include "features/commissions/net/node_board_interaction.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <limits>
#include <vector>

namespace aoc::net {

namespace {
// CommissionCatalog::named's own comparison: letters and digits, lower case.
std::string squashed(const std::string& text) {
    std::string out;
    for (const char c : text)
        if (std::isalnum(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}
}  // namespace

std::variant<GmBoardAccept::Taken, GmBoardAccept::Refused> GmBoardAccept::resolve(
    const aoc::world::CommissionCatalog& catalog, const aoc::world::NodeBoardOffers& offers, const std::string& words,
    bool game_master) {
    if (!game_master) return Refused{"Only a game master takes a row off its board's list."};
    std::vector<const aoc::world::Commission*> rows;
    for (const auto* each : catalog.named(words))
        if (!offers.placements(each->quest).empty()) rows.push_back(each);
    if (rows.empty()) return Refused{"No node board offers \"" + words + "\"."};
    if (rows.size() > 1) {
        // A whole name wins over the longer names that contain it.
        const auto key = squashed(words);
        std::vector<const aoc::world::Commission*> exact;
        for (const auto* each : rows)
            if (squashed(each->name) == key) exact.push_back(each);
        if (exact.size() == 1) {
            rows = exact;
        } else {
            std::string listed;
            for (const auto* each : rows) listed += (listed.empty() ? "" : ", ") + each->name;
            return Refused{fmt::format("\"{}\" names {} rows: {}", words, rows.size(), listed), true};
        }
    }
    const auto* commission = rows.front();
    const auto place = offers.placements(commission->quest).front();
    Taken taken;
    taken.commission = commission;
    auto& site = taken.site;
    site.row.id = std::string(NodeBoardInteraction::kIdPrefix) + "gm:" + commission->name;
    site.row.node = place.node;
    site.row.definition = place.definition;
    site.row.definition_name = offers.definition_name(place.definition);
    site.row.kind = "node";
    site.row.commissions = {commission->quest};
    site.label = fmt::format("{} (GM, node {:#x})", site.row.definition_name, place.node);
    site.refresh = std::numeric_limits<double>::infinity();
    return taken;
}

}  // namespace aoc::net
