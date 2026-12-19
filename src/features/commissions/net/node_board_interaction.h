#pragma once
// A 78 (ServerInteractWithInteractableComponent) on the InteractableComponent of a commission board or a drop box that
// PlotActors stands at a node (PlotActors::Board, ::Box). C5's own boards and boxes (net/game_server/commissions.inl)
// answer their F themselves; this is the same window for the others, so one list, one dialog, one 718 and one 994 serve
// both kinds of board: a node board is a CommissionBoardSite like C5's, and a connection's previews and open window are
// kept by its id (ClientState::commission_previews, CommissionWindow::board).
//
// * A board sends its list for this character (handle 56) and opens its dialog (190). What it offers is NodeBoardOffers'
//   list for the board's t61 definition at its node: a draw from the pool the definition's rule gives (the biome of the
//   zone of influence the node stands in, or the node and its level), of the definition's CommissionsPerBoard, for the
//   refresh window now (the definition's own RefreshTimeMinutes, counted on the synchronized clock). Every player and
//   every server process gets the same list in one window; the window's start is the list's TimeOfLastRefresh
//   (CommissionBoardSite::refresh). The Mayoral Hall's Default, whose population instance names no t61 record, is opened
//   over CommissionBoard_Adventure, the record of every other NodeDefault (node_board_interaction.cpp record_of). A board
//   with nothing to offer yet (a Hunting board at a TUR node, whose kill commissions are tagged Slayer where the Hunting
//   filter takes Cull; a Dunir board, whose record's rule is none) opens empty, with one message; a board that did not
//   open at all (INodeBoardSink::open_board false) sends no such message, the sink having said why.
// * The Mayoral board's F completes AR_MayoralCommission, OpenMayoralCommissionBoard (EActionResponse 6, client type layout
//   SDK/client type layout). The client opens its "Mayoral Commission Board" window only on the server's 229
//   ClientReceiveMayoralCommissions, so the sink sends that: the node's bought mayoral commissions
//   (INodeBoardSink::open_mayoral_board; docs/mayor-commissions.md "The Mayoral board"). The sink sends the 229 through
//   MayorCommissions::open_board, and the ordinary window 190 only when AOC_MAYORAL_BOARD_DIALOG=1. It reaches as its ICD does,
//   ICD_Mayoral_Commission_Board_PID (CacheDB t155 0x5429e874ee51025c): InteractRadius 200 and InteractTolerance 30, and the
//   1.5 m more this server allows F on a drop box (TurnInBoxClass::kHeightSlackCm), the board's z being the design's.
// * A drop box opens its window (191, with its node).
//
// GameServer's only part is the sink.
#include "features/commissions/data/node_board_offers.h"
#include "features/plots/net/plot_actors.h"
#include "net/connection/client_state.h"
#include "world/commission_catalog.h"
#include "world/gathering/node_biome.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::net {

/// F on a node's Mayoral Commission Board, within its reach: what the sink sends the node's list for.
struct MayoralBoardPress {
    std::string id;               // NodeBoardInteraction::kIdPrefix and the spawn's key
    std::string label;            // "Vhalgadim's Mayoral commission board"
    int64_t node = 0;             // the board's node (PlotActors::Board::node): whose bought commissions it lists
    std::array<double, 3> at{};   // where it stands
};

class INodeBoardSink {
public:
    virtual ~INodeBoardSink() = default;
    /// The node's display name, empty for a node the catalog lacks (CityNodeCatalog::label).
    virtual std::string node_name(int64_t node) = 0;
    /// The biome of the zone of influence the point `at` stands in (gathering_node_biome, the rule a harvest's
    /// GetNodeBiome follows); unset where no zone is known.
    virtual aoc::world::GatheringNodeBiome node_biome(const std::array<double, 3>& at) = 0;
    /// The node's level (an ENodeLevel value, 0 Wilderness to 6 Metropolis) as the server holds it now: what a board's
    /// by_node gates are held against (NodeBoardOffers::pool). NodeLevelService::level_if_loaded, which never reads the
    /// store and answers Wilderness before the table is loaded.
    virtual uint8_t node_level(int64_t node) = 0;
    /// The synchronized clock in seconds (GameServer::synchronized_seconds, world/game_clock.h; docs/cooldown-clock.md):
    /// what a board's refresh window is counted on, as C5's boards count theirs (commission_refresh_time) and as the
    /// client counts its countdown to the next refresh.
    virtual double synchronized_seconds() = 0;
    /// The board's list for this connection's character (handle 56) and its dialog (190), the board kept as the open one
    /// (GameServer::open_commission_board). True once the dialog went out. False when the board did not open: a callout
    /// says so for a character whose commissions could not be read, and a connection with no character at all gets
    /// nothing; either way the sink has said why in the log, and the board's empty-list message is not sent.
    virtual bool open_board(ClientState& cs, const std::string& client_key,
                            const aoc::world::CommissionBoardSite& site) = 0;
    /// A drop box's window (191, naming `node`), `id` kept as the open one (GameServer::open_turn_in_window). Nothing is
    /// sent for a connection with no character, and the log says so.
    virtual void open_turn_in_window(ClientState& cs, const std::string& client_key, const std::string& id,
                                     const std::string& label, uint64_t node) = 0;
    /// A callout to the connection (GameServer::send_trade_callout); false: not sent.
    virtual bool send_callout(ClientState& cs, const std::string& client_key, const std::string& text) = 0;
    /// The Mayoral board's window: 229 with the node's bought mayoral commissions for this character (MayorCommissions::
    /// open_board), the board kept as the open one (ClientState::mayoral_board; GameServer::open_mayoral_board). The sink says
    /// in the log what it sent or why not.
    virtual void open_mayoral_board(ClientState& cs, const std::string& client_key, const MayoralBoardPress& board) = 0;
};

class NodeBoardInteraction {
public:
    /// A node board's or drop box's id in ClientState's commission windows and previews, and in a commission's
    /// CommissionInstance::board: this and the spawn's key (PlotActors::Board::key). No C5 id begins with it: those begin
    /// with a crafting place's key (test_commission_catalog).
    static constexpr std::string_view kIdPrefix = "plot:";
    /// What a board with nothing to offer says when it opens: this server's own wording, no capture shows retail's.
    static constexpr std::string_view kEmptyBoardMessage = "No commissions are posted on this board yet.";
    /// ICD_Mayoral_Commission_Board_PID (CacheDB t155 0x5429e874ee51025c): InteractRadius 200, InteractTolerance 30.
    static constexpr double kMayoralInteractRadiusCm = 200, kMayoralInteractToleranceCm = 30;
    /// How far F reaches a Mayoral board: its ICD's radius and tolerance and TurnInBoxClass::kHeightSlackCm, 380 cm.
    static constexpr double kMayoralReachCm =
        kMayoralInteractRadiusCm + kMayoralInteractToleranceCm + aoc::world::TurnInBoxClass::kHeightSlackCm;

    /// `board` and `box` are the classes F's reach comes from (design/commissions.json, CommissionCatalog::board_class()
    /// and box_class()): C5's, which these boards share.
    NodeBoardInteraction(const PlotActors& actors, const aoc::world::NodeBoardOffers& offers,
                         const aoc::world::CommissionBoardClass& board, const aoc::world::TurnInBoxClass& box,
                         INodeBoardSink& sink);

    /// False: the 78 names no node board or drop box, the next owner's turn. True once it names one, whatever came of it.
    bool interact(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                  uint64_t payload_bits);

    /// The node board whose id is `id` (kIdPrefix and its spawn key), with where it stands and what it offers; nothing
    /// for any other id, a retired board, or a drop box. What a 718 finds the board of a preview by
    /// (GameServer::commission_board_site).
    std::optional<aoc::world::CommissionBoardSite> board_site(const std::string& id) const;

    /// "Winstead's commission drop box": the log's name for a drop box (994's too, GameServer::handle_turn_in_items).
    std::string box_label(const PlotActors::Box& box) const;

private:
    // The board as a site: its t61 record's row (what it offers at `biome`, at its node's level, in the refresh window now),
    // that window's start, its guid, where it stands, its label.
    aoc::world::CommissionBoardSite site_of(const PlotActors::Board& board, const std::optional<uint8_t>& biome) const;
    std::string board_label(const PlotActors::Board& board) const;
    std::string node_label(int64_t node) const;
    void press_board(ClientState& cs, const std::string& client_key, const PlotActors::Board& board);
    void press_box(ClientState& cs, const std::string& client_key, const PlotActors::Box& box);

    const PlotActors& actors_;
    const aoc::world::NodeBoardOffers& offers_;
    INodeBoardSink& sink_;
    double board_reach_cm_;
    double box_reach_cm_;
};

}  // namespace aoc::net
