#include "features/commissions/net/node_board_interaction.h"

#include "features/anticheat/data/rules.h"
#include "protocol/emit/home_attunement_codec.h"
#include "world/commission_state.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::net {

namespace {

// CommissionBoard_NodeMayoral's class path ends so (PlotActors::Board::class_path); its F is the mayor's board, not this one.
constexpr std::string_view kMayoralClass = ".CommissionBoard_NodeMayoral_C";

// CommissionBoard_NodeDefault's class path ends so, and CommissionBoard_Adventure 0x5429e5ce3afc0000 is the t61 record every
// NodeDefault whose population instance names one names (design/plot-populations.json: instance 0x5429e7926dce0019 of sets
// 0x5429e54bb66d0002 and 0x5429e54bb67c0003, the Encampment's and the Crossroads' board, and Joeva's layout board
// 0x5429e8768b290055; docs/plot-actors.md "Classes and levels").
constexpr std::string_view kDefaultClass = ".CommissionBoard_NodeDefault_C";
constexpr uint64_t kAdventureRecord = 0x5429e5ce3afc0000ULL;

// The t61 record a board is opened over: its population instance's CommissionBoardId, and for a NodeDefault whose instance
// names none -- the Mayoral Hall's (sets 0x5429e51976d63942 and 0x5429e51976d63cf0, entry 8: a Village's and a Town's only
// NodeDefault, docs/plot-actors.md "Classes and levels") -- CommissionBoard_Adventure, the record of the NodeDefault it replaces
// from Village on. Retail sends the Hall's board as it sends the Adventure ones: Wildport's Hall board (tankdying pkt3074, on
// BuildingRecordGuid 0x634551ba5684 Default_Townhall_Building) and Joeva's Adventure boards (pkt560, pkt612) all leave
// CommissionBoardId (h23) unsent, where every NodeArtisan open sends it (design generator:1251-1288,
// :150-163, :187-200; plot_actors.cpp board_placement), so the client holds one record for both. Which record a retail Hall
// board's list (handle 56) names is not captured; this is an inference (docs/crafting.md 2.4, "The Hall's Default board").
// Any other board without a record stays 0, and lists nothing.
uint64_t record_of(const PlotActors::Board& board) {
    if (board.definition) return static_cast<uint64_t>(board.definition);
    return board.class_path.ends_with(kDefaultClass) ? kAdventureRecord : 0;
}

// What a board's class names it: "Artisan" of ".../CommissionBoard_NodeArtisan.CommissionBoard_NodeArtisan_C".
std::string kind_of(const std::string& class_path) {
    const auto dot = class_path.rfind('.');
    std::string name = dot == std::string::npos ? class_path : class_path.substr(dot + 1);
    constexpr std::string_view prefix = "CommissionBoard_Node";
    if (name.ends_with("_C")) name.resize(name.size() - 2);
    if (name.starts_with(prefix)) name.erase(0, prefix.size());
    return name;
}

}  // namespace

NodeBoardInteraction::NodeBoardInteraction(const PlotActors& actors, const aoc::world::NodeBoardOffers& offers,
                                           const aoc::world::CommissionBoardClass& board,
                                           const aoc::world::TurnInBoxClass& box, INodeBoardSink& sink)
    : actors_(actors),
      offers_(offers),
      sink_(sink),
      board_reach_cm_(board.reach_cm()),
      box_reach_cm_(box.press_reach_cm()) {}

bool NodeBoardInteraction::interact(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto request = emit::HomeAttunementCodec::read_interact(data, data_len, pos, payload_bits);
    if (!request) return false;
    if (const auto board = actors_.board_for_ic(request->interactable)) {
        press_board(cs, client_key, *board);
        return true;
    }
    if (const auto box = actors_.box_for_ic(request->interactable)) {
        press_box(cs, client_key, *box);
        return true;
    }
    return false;
}

std::optional<aoc::world::CommissionBoardSite> NodeBoardInteraction::board_site(const std::string& id) const {
    if (!id.starts_with(kIdPrefix)) return std::nullopt;
    const auto board = actors_.board_for_key(id.substr(kIdPrefix.size()));
    if (!board) return std::nullopt;
    return site_of(*board, sink_.node_biome(board->at).biome);
}

std::string NodeBoardInteraction::box_label(const PlotActors::Box& box) const {
    return fmt::format("{}'s commission drop box", node_label(box.node));
}

aoc::world::CommissionBoardSite NodeBoardInteraction::site_of(const PlotActors::Board& board,
                                                              const std::optional<uint8_t>& biome) const {
    aoc::world::CommissionBoardSite site;
    auto& row = site.row;
    row.id = std::string(kIdPrefix) + board.key;
    row.node = static_cast<uint64_t>(board.node);
    row.class_path = board.class_path;
    row.definition = record_of(board);
    row.definition_name = offers_.definition_name(row.definition);
    row.kind = "node";
    row.position_cm = board.at;
    // The window is the t61 record's own RefreshTimeMinutes (NodeBoardOffers::refresh_minutes: the file's, 60 where it gives
    // none), not C5's board class's; the list is that window's draw, so the same for every player in it.
    site.refresh = aoc::world::commission_refresh_time(sink_.synchronized_seconds(),
                                                       offers_.refresh_minutes(row.definition));
    row.commissions = offers_.list(row.definition, row.node, sink_.node_level(board.node), biome, site.refresh);
    site.board_guid = board.board_guid;
    site.label = board_label(board);
    return site;
}

std::string NodeBoardInteraction::board_label(const PlotActors::Board& board) const {
    return fmt::format("{}'s {} commission board", node_label(board.node), kind_of(board.class_path));
}

std::string NodeBoardInteraction::node_label(int64_t node) const {
    auto name = sink_.node_name(node);
    return name.empty() ? fmt::format("node {:#x}", static_cast<uint64_t>(node)) : name;
}

void NodeBoardInteraction::press_board(ClientState& cs, const std::string& client_key, const PlotActors::Board& board) {
    if (board.class_path.ends_with(kMayoralClass)) {
        // Its F is OpenMayoralCommissionBoard (EActionResponse 6): the node's mayoral commissions, not a t61 list, within
        // the Mayoral board's own reach (kMayoralReachCm).
        const auto label = board_label(board);
        if (!aoc::anticheat::within_reach(cs.position_current, board.at, kMayoralReachCm)) {
            spdlog::info("[Commission] {} asks {} for its window from past its {:.0f} cm, or from nowhere known; refused",
                         client_key, label, kMayoralReachCm);
            return;
        }
        spdlog::info("[Commission] {} presses F on {} (OpenMayoralCommissionBoard 6): the node's bought commissions go in "
                     "a 229", client_key, label);
        sink_.open_mayoral_board(cs, client_key, {std::string(kIdPrefix) + board.key, label, board.node, board.at});
        return;
    }
    if (!aoc::anticheat::within_reach(cs.position_current, board.at, board_reach_cm_)) {
        spdlog::info("[Commission] {} asks {} for its window from past its {:.0f} cm, or from nowhere known; refused",
                     client_key, board_label(board), board_reach_cm_);
        return;
    }
    const auto biome = sink_.node_biome(board.at);
    const auto site = site_of(board, biome.biome);
    spdlog::info("[Commission] {} presses F on {} (t61 {}, {}): {} commission(s) on its list", client_key, site.label,
                 site.row.definition_name.empty() ? std::string("no definition") : site.row.definition_name,
                 biome.said, site.row.commissions.size());
    if (!sink_.open_board(cs, client_key, site)) {
        spdlog::info("[Commission] {} did not open for {}: no list and no window were sent, and no message about an "
                     "empty board either", site.label, client_key);
        return;
    }
    if (site.row.commissions.empty() && !sink_.send_callout(cs, client_key, std::string(kEmptyBoardMessage)))
        spdlog::warn("[Commission] The message of {} could not be sent to {}", site.label, client_key);
}

void NodeBoardInteraction::press_box(ClientState& cs, const std::string& client_key, const PlotActors::Box& box) {
    const auto label = box_label(box);
    if (!aoc::anticheat::within_reach(cs.position_current, box.at, box_reach_cm_)) {
        spdlog::info("[Commission] {} asks {} for its window from past its {:.0f} cm, or from nowhere known; refused",
                     client_key, label, box_reach_cm_);
        return;
    }
    sink_.open_turn_in_window(cs, client_key, std::string(kIdPrefix) + box.key, label,
                              static_cast<uint64_t>(box.node));
}

}  // namespace aoc::net
