#pragma once
// What a commission board a node stands offers, by the t61 CommissionBoard record the board is opened over
// (docs/crafting.md 2.4; design/node-board-offers.json, written by design generator). A definition's
// rule is by_biome -- CommissionBoard_Artisan: the T1 and T2 Artisan commissions (TurnIn, Gather, Collect and fishing) retail
// tags Biome.<the node's ZOI biome> (gathering_node_biome, world/gathering/node_biome.h) --, by_node -- a list per node, each entry with the
// node levels it is offered at -- or none: nothing runnable yet, and a board opened over it is empty. A definition also
// gives how many commissions its board lists at a time and how long that list lasts (per_board, refresh_minutes). What
// a rule gives is the board's pool; a board lists a draw from it, one per refresh window (list()). An offer is the
// quest id of one of CommissionCatalog's commissions (design/commissions.json), so a list resolves through
// CommissionCatalog::commission(). Data only: which actor stands where, and what a board sends, are its callers'.
#include "world/commission_catalog.h"

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// A commission board standing at a node: its catalog-shaped row (class, definition, node, spawn, where it stands --
/// row.position_cm --, offers) and what a board's list and a player's message need beside it.
struct CommissionBoardSite {
    CommissionBoardRow row;
    /// ACommissionBulletinBoard::BoardGuid, as CommissionBoardEmitter::board_guid_for(spawn, node) mints it.
    std::array<uint32_t, 4> board_guid{};
    std::string label;          // "Dunir's Artisan commission board": the log's and a player's name for it
    /// The TimeOfLastRefresh the board's list belongs to: the start of the refresh window the list was drawn for
    /// (commission_refresh_time, world/commission_state.h), on the synchronized clock. What the client counts its
    /// countdown down from, and what the previews and the "completed since" marks are kept by. A C5 board's window is its
    /// board class's refresh_minutes, a node board's is its t61 record's (NodeBoardOffers::refresh_minutes).
    double refresh = 0;
};

class NodeBoardOffers {
public:
    /// Throws (a std::exception) for a document it cannot read: a key or a type the schema needs and it lacks, a
    /// definition id that is not a record id, a rule that is neither by_biome, by_node nor none, a biome that is not an
    /// EBiomeType name, a quest listed twice for one biome; a by_node key that is not a record id, a node listed twice, a
    /// quest listed twice for one node, a min_level or max_level that is not a whole number from 0 to 6, a min_level above
    /// its max_level; a per_board of 0, and a per_board or refresh_minutes that is not a whole number. A by_node entry
    /// that gives no min_level is offered from level 0, one that gives no max_level up to level 6.
    static NodeBoardOffers from_json(const nlohmann::json& document);
    /// An absent file is no offers at all (empty()), as CommissionCatalog::load's is no board: a board opened over it
    /// is empty, and the caller says why. A file that is there and malformed throws, as from_json does.
    static NodeBoardOffers load(const std::filesystem::path& path);

    bool empty() const { return definitions_.empty(); }
    /// The record's own name ("CommissionBoard_Artisan"); empty for a definition the file does not list.
    std::string definition_name(uint64_t definition) const;
    /// How many commissions a board opened over t61 record `definition` lists at a time (its CommissionsPerBoard,
    /// client type layout): the file's per_board, 8 where the file gives none and
    /// for a definition the file does not list.
    uint32_t per_board(uint64_t definition) const;
    /// How many minutes such a board's list lasts (its RefreshTimeMinutes, client type layout): the
    /// file's refresh_minutes, 60 where the file gives none and for a definition the file does not list (0, a hall's
    /// default board, among them).
    uint32_t refresh_minutes(uint64_t definition) const;

    /// What a board opened over t61 record `definition` can list at the node `node` (a record id), a node of level
    /// `level` (an ENodeLevel value, 0 Wilderness to 6 Metropolis; NodeLevelService::level_if_loaded) in the ZOI biome
    /// `biome` (an EBiomeType value; unset when the node stands in no ZOI): its pool, which list() draws from, in the
    /// order the file gives it. By_biome: the biome's list, whatever the node and its level. By_node: the node's entries
    /// whose min_level to max_level holds `level`. Empty for a rule none, a definition the file does not list (0, a
    /// hall's default board, among them), no biome (by_biome), and a biome or node the definition has no list for.
    std::vector<uint64_t> pool(uint64_t definition, uint64_t node, uint8_t level, std::optional<uint8_t> biome) const;
    /// A board that can offer a quest, whatever the node's level or window: the t61 record, and the node of a by_node
    /// entry (0 for a by_biome one, whose pool no node limits).
    struct Placement {
        uint64_t definition = 0;
        uint64_t node = 0;
    };
    /// Every record (and node, for a by_node one) whose pool holds `quest` at some level, in the records' and nodes'
    /// order; what a game master's `!commission accept` takes a row from when the window's list does not hold it.
    std::vector<Placement> placements(uint64_t quest) const;
    /// `count` of `candidates`, chosen from `seed`, in `candidates`' order; all of them when `count` is their number or
    /// more. The same arguments give the same ids on every compiler and in every server process, so it is spelled out:
    /// std::shuffle, std::uniform_int_distribution and std::hash are implementation-defined, and GCC and MSVC would
    /// differ. SplitMix64 from `seed` (next(): z = state += 0x9E3779B97F4A7C15; z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9;
    /// z = (z ^ z >> 27) * 0x94D049BB133111EB; z ^ z >> 31), a partial Fisher-Yates over the indices (for i below
    /// `count`: j = i + next() % (n - i), swap i and j), the first `count` indices put back in order.
    static std::vector<uint64_t> draw_offers(const std::vector<uint64_t>& candidates, uint64_t seed, size_t count);
    /// What a board lists for the refresh window that began at `refresh` (commission_refresh_time's answer, on the
    /// synchronized clock; its whole second is what counts): per_board(definition) of pool(), drawn from a seed of the
    /// record, the node and the window. The same window gives every player, and every server process, the same list;
    /// the next window gives another.
    std::vector<uint64_t> list(uint64_t definition, uint64_t node, uint8_t level, std::optional<uint8_t> biome,
                               double refresh) const;

private:
    // ENodeLevel::Metropolis, the highest node level (client type layout; cCount = 7 is a count).
    static constexpr uint8_t kMaxLevel = 6;
    // The t61 records' CommissionsPerBoard is 8 on all five, RefreshTimeMinutes 30 on Adventure and Generic and 60 on the
    // three others (the "boards" rows of design generator, CacheDB CL439850, which
    // build_offers() copies into the offers file: design generator:1558; docs/crafting.md 2.4).
    static constexpr uint32_t kDefaultPerBoard = 8;
    static constexpr uint32_t kDefaultRefreshMinutes = 60;
    // A by_node entry: the quest, and the node levels it is offered at, both ends included.
    struct NodeEntry {
        uint64_t quest = 0;
        uint8_t min_level = 0;
        uint8_t max_level = kMaxLevel;
    };
    enum class Rule { None, ByBiome, ByNode };
    struct Definition {
        std::string name;
        Rule rule = Rule::None;
        uint32_t per_board = kDefaultPerBoard;
        uint32_t refresh_minutes = kDefaultRefreshMinutes;
        std::map<uint8_t, std::vector<uint64_t>> by_biome;   // EBiomeType -> quest ids
        std::map<uint64_t, std::vector<NodeEntry>> by_node;  // node record id -> its entries, in the file's order
    };
    std::map<uint64_t, Definition> definitions_;
};

}  // namespace aoc::world
