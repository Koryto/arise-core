#pragma once
// The commission boards and turn-in boxes of the six starting areas and
// Lionhold, and the commissions each board offers (docs/crafting.md,
// sections 2.4 and C5).
//
// `design generator` writes `design/commissions.json`
// from the boards lane as its verifier corrected it and from CacheDB
// (design generator, lionhold_cachedb.py). Read here:
//
//  * the board class's constants (ACommissionBulletinBoard's checksum
//    181951022, ICD_PID_CommissionBoard and its one input, the reach) and the
//    turn-in box's (TurnInBox_C, 2621181968; a legacy box's IAD and
//    Interaction_Not_Set in mode 2, a commission box's IAD, ICD and
//    PID_CommisionTurnInBox);
//  * the 10 boards and the 8 boxes: one of each at Aven's End, Briarmoor and
//    the two starter villages, two of each at the Anvils trade outposts (the
//    ArtisanPOI set's StartingArea pair and the Emberspring set's Artisan
//    pair), and Lionhold's two boards (AS_CommissionBillboard_Lionhold and
//    AS_CommissionBoard_Artisan, R2-7), which no shipped set places: their
//    rows are placed from the report and say so ("placement": "reported"),
//    and stand only under config/crafting.json's
//    commission_reported_placements (CraftingSettings::stands); each in its
//    place's node, and each board with the quests it offers;
//  * the 420 commissions, 178 Kill, 15 TurnIn, 151 GoTo, 52 Gather, 14 Collect, 5 GoToSteps and 5 InteractSteps. The Kill: the 16
//    BASE_COM kill commissions of the starter boards (the objective's count
//    -- 4 Rocklings, not the title's 3 --, and the spawn records its target
//    sets place, which is what a kill is credited by) and the 162
//    that the Adventure and Hunting boards of a node list (no targets, their
//    spawn records the t230 records the TagQuery counts). The TurnIn: the
//    Mining turn-ins an Artisan board offers by its
//    place's biome (the item and how many): the nine T1 ones, the outposts'
//    six Anvils ones and Lionhold's three Riverlands ones, which are all that
//    C5's Artisan boards offer, and the six T2 and T3 ones that the node boards'
//    Artisan lists add (T2: ZhaKara and Bagkindo, Anvils; Tin, Riverlands. T3:
//    Sapphire, Veinlock and Tharaxite, Anvils), which follow the go-tos. The GoTo: the go-to commissions that the
//    Adventure boards of a node list and a Hunting board does not, each done
//    where its Hidden area is (`goto_areas`), with no targets, spawns or
//    item. The Gather and Collect: the other 63 T1, T2 and T3 Artisan commissions
//    of the node boards' Artisan lists (the rows after the six turn-ins): a Gather
//    is credited by one harvest of one of its gathering interactions, a Collect
//    by the filter items held, and the ten fishing ones are a Collect followed
//    by the TurnIn of the fish (`next`); none has a map marker. The last two
//    rows are the Anvils' bear-pelt Collect commissions (5 pelts each, Cull
//    tagged), which the Hunting and Adventure boards of an Anvils node list
//    beside the kills: no `next`, no marker, the pelts are not taken. The last 5 rows are the GoToSteps: the five SAN go-tos of
//    several points (docs/crafting.md 2.4, "The five SAN go-tos of several steps"), N GoTo points (`steps`, world/commission_steps.h)
//    and a Custom that completes at N, the row's `objective`; the Adventure boards at Aithanahr, Azmaran and Sunhaven list them (design/node-board-offers.json). Each has its reward (its table evaluated at its level, or retail's captured values), and a kill
//    commission has its map markers (C5c): the circles over where its
//    creatures stand, for a node board's kill over the records retail's
//    marker rule keeps (docs/crafting.md 2.4), and none when it keeps no
//    placed one; a go-to has the one circle its objective's override sets.
//  * after those 419, the 304 mayoral commissions (rows with "mayoral": a
//    node's mayor buys them, and the node's Mayoral Commission Board offers
//    them, docs/mayor-commissions.md): 257 Kill, 11 TurnIn of any item of
//    its filter (`turn_in_items`), 35 Collect then a TurnIn of any of its
//    filter's (`then.items`) and one GoTo of four areas; 22 of the 326
//    records have no row (design generator prints why).
#include "world/trade_catalog.h"
#include "world/commission_steps.h"
#include "world/goto_arrival.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

/// A commission's first objective: kill creatures of its target sets, deliver
/// an item to a Commission Drop Box, go to a place (GoTo: done once its
/// holder stands in one of its `goto_areas`, world/goto_arrival.h), harvest
/// (Gather: one count per harvest of one of its `gather_interactions`) or hold
/// items (Collect: the count is how many of its `filter_items` the character
/// carries). A Collect may be followed by a TurnIn (`Commission::next`). A GoToSteps commission goes
/// to several places: N GoTo points in `steps`, each done in one of its own areas, and a Custom objective, the row's
/// `objective`, that completes at N points. An InteractSteps commission is the same machine with Interact points: each names one
/// actor def (`interact`) and is awake and hidden until its own success (the five SAN Investigate commissions, docs/crafting.md 2.4).
enum class CommissionObjectiveType { Kill, TurnIn, GoTo, Gather, Collect, GoToSteps, InteractSteps };

std::string_view commission_objective_type_name(CommissionObjectiveType type);

struct CommissionRewardItem {
    uint64_t item = 0;
    std::string name;
    uint32_t count = 1;
    uint32_t quality = 1;
};

/// One XP line of a reward: what the FRewardInstance names -- Adventuring
/// under the leveling types' table, or a profession (t49) under its own --
/// and the leveling type the grant goes to (Adventuring, or the
/// profession's LevelingTypeDef).
struct CommissionExperience {
    uint64_t id = 0, type = 0;   // the wire's FDesignDataObjectId
    std::string name;
    uint64_t leveling_type = 0;  // the grant's
    int32_t amount = 0;
};

/// The two currencies a mayoral commission's tables pay (t82 FCurrencyDefRecord, wire type kCurrencyDefType).
inline constexpr uint64_t kNodeCurrencyDef = 0x5429e4be54e80001ULL;        // Node_Currency_Def: the wallet's settlement scrip
inline constexpr uint64_t kNodeReputationCurrency = 0x5429e4ac1dcc0000ULL; // NodeToPlayerReputation: reputation with the node
inline constexpr uint64_t kCurrencyDefType = 0x031b614702f93f9cULL;

/// One FRewardInstance.Currency line a mayoral commission's tables pay (design/commissions.json reward.currency,
/// design generator mayoral_currency; docs/mayor-commissions.md "Currency"): Rep 250 / 500 / 1000 for a
/// citizen of the commission's node, and 8 scrip (the War rows' 500 / 8; retail's journal shows 500 / 12 to a Noble).
struct CommissionCurrency {
    uint64_t currency = 0, type = 0;  // FCurrencyDefId: kNodeCurrencyDef or kNodeReputationCurrency, type kCurrencyDefType
    std::string name;
    int32_t amount = 0;               // what a Peasant, Commoner or Liege is paid; at least 1
    bool citizen_only = false;        // the table's Node_IsPlayerCitizenOfNode(player, the commission's node)
    bool rank_bonus = false;          // x1.5, truncated, at Noble or Aristocrat with that node (t217 Tier4 "Increased Scrip")
};

/// What completing it pays. `sample` is true for retail's captured values (the
/// seven commissions a capture holds, and the nine whose table is a bare loot
/// table with no XP line); every other row is its reward table evaluated at the
/// commission's own level (docs/crafting.md C5c, #174). `tables` are the t255
/// tables the FRewardInstance names as its SourceTables. `currency` is a mayoral
/// row's (none on any other row): commission_currency_paid says what one player is paid.
struct CommissionReward {
    bool sample = true;
    std::vector<std::pair<uint64_t, std::string>> tables;
    std::vector<CommissionRewardItem> items;
    int32_t node_xp = 0;
    std::vector<CommissionExperience> experience;
    std::vector<CommissionCurrency> currency;
};

/// Who a commission's currency is paid to, at the commission's node: a citizen (or its mayor) and the rank
/// (features/nodes/data/node_reputation_ranks.h: 0 Peasant .. 3 Noble, 4 Aristocrat).
struct CommissionPayee {
    bool citizen = false;
    uint8_t rank = 0;
};

struct CommissionCurrencyPaid {
    uint64_t currency = 0, type = 0;
    int32_t amount = 0;
    bool operator==(const CommissionCurrencyPaid&) const = default;
};

/// The rank from which a rank_bonus line pays x1.5: Noble (buy_order_node_currency's rule, features/nodes/data/buy_order.h;
/// restated because world/ does not include features/).
inline constexpr uint8_t kCommissionBonusRank = 3;

/// What `reward`'s currency pays `payee`: one entry per currency, in the order each first appears (FRewardInstance.Currency
/// is a TMap, which keeps that order), equal ones summed. A citizen-only line is left out for a non-citizen; a rank_bonus
/// line pays amount * 3 / 2 (truncated) at rank >= kCommissionBonusRank.
std::vector<CommissionCurrencyPaid> commission_currency_paid(const CommissionReward& reward, const CommissionPayee& payee);

/// The second objective of a two-objective commission: the TurnIn after a
/// Collect (the Artisan fishing commissions, CacheDB t365/t366: a Collect of the
/// fish, then a TurnIn of it). It wakes when the first objective is done.
/// ponytail: two objectives, the only shape the Artisan data has; a vector when a third appears.
struct CommissionNextObjective {
    uint64_t objective = 0;    // t366
    std::string objective_name;
    CommissionObjectiveType type = CommissionObjectiveType::TurnIn;
    uint32_t count = 1;
    uint64_t item = 0;         // what the TurnIn takes: the first of `items` when its filter names several
    std::string item_name;
    /// Every item the TurnIn's filter (TurnInData.Filter.ItemsIds) takes, sorted, `item` among them; empty when it takes
    /// `item` alone (the Artisan fishing commissions). A mayoral Collect-then-TurnIn's TurnIn takes any of five lumbers or
    /// eight fish.
    std::vector<uint64_t> items;
    /// The objective's bDefaultAwake: what its Awake variable says while it sleeps.
    bool default_awake = true;
};

/// A mayoral commission's own terms (CommissionData of its t365 record; design/commissions.json "mayoral"): a node's mayor
/// buys it, and a player takes it from the node's Mayoral Commission Board (229 / 382, docs/mayor-commissions.md).
struct MayoralCommissionTerms {
    /// AllowMultipleCompletion: whether one character may complete it again while the same bought commission runs.
    bool allow_multiple_completion = false;
    /// MayoralCompletionCount: how many completions the node's commission takes (the board's 0/100).
    int32_t completion_count = 0;
    /// MoneyCost (copper the node's treasury pays for it), Expiration (how long a bought one runs) and Cooldown (how long it
    /// is not dealt again after): 50000, 48 h and 6 h on 321 of the 326 records, 500000, 24 h and 72 h on the five War ones.
    /// MayorCommissionCatalog::terms(record) holds a purchase to these.
    int64_t money_cost = 0;
    int64_t expiration_seconds = 0;
    int64_t cooldown_seconds = 0;
    /// CommissionData.RewardId (t365 FNodeRewardId): the t215 node reward the node is given when the commission is done, 0 where
    /// the record names none (MayorNodeRewardCatalog, design/mayor-node-rewards.json).
    uint64_t node_reward = 0;
};

struct Commission {
    uint64_t quest = 0;        // t365 NarrativeQuestV2
    std::string name;          // RVR_BASE_COM_AvensEnd_Slay_Bandits_Common
    std::string title;         // "Outside Society"
    std::string summary;       // "Slay 4 Bandits"
    uint64_t objective = 0;    // t366
    std::string objective_name;
    CommissionObjectiveType type = CommissionObjectiveType::Kill;
    uint32_t count = 1;
    /// The t230 spawn records whose creatures count toward a Kill objective,
    /// sorted: for a C5 kill the records its row's targets place, for a node
    /// board's kill (its row lists no targets) the records of its TagQuery's
    /// credit set that place a creature of it (docs/crafting.md 2.4).
    std::vector<uint64_t> spawns;
    /// A node board's or a mayor's kill: the t229 assets
    /// (NpcPlacement::definition_guid) of the credit set's creatures its spawns
    /// place, sorted. A kill counts only when the creature's asset is one of
    /// them too: one record can place several kinds of creature
    /// (RVR_M7_Front_Yard's mixed record draws a Raven or an Agitated Grem),
    /// and the record alone counted the Grem toward the raven culls (#1684,
    /// #1686). Empty for a C5 kill, whose target is the record itself and
    /// which is credited by its spawns alone.
    std::vector<uint64_t> assets;
    uint64_t item = 0;         // a TurnIn's item: the first of `turn_in_items` when its filter names several
    std::string item_name;
    /// Every item a TurnIn's filter (TurnInData.Filter.ItemsIds) takes, sorted, `item` among them; empty when it takes
    /// `item` alone (the Artisan turn-ins). A mayoral War commission takes any of 13 T1 resources, 20 in all.
    std::vector<uint64_t> turn_in_items;
    /// Where the map shows the objective once accepted (field 3); none for
    /// a TurnIn, as retail's. A GoTo's are the circles its design data's
    /// override sets (the one the client draws), which are not its areas: it
    /// is done where `goto_areas` are.
    std::vector<CommissionMarker> markers;
    /// A GoTo's areas: the Hidden location of its GoToData (display 2), which
    /// standing in decides (world/goto_arrival.h `goto_reached`: the radius
    /// and kGoToSlackCm more, on the ground plane). Only a GoTo row must list
    /// them (from_json refuses one that does not), and the generated file
    /// writes a goto list on GoTo rows only. The list of a Kill or a
    /// TurnIn row is kept as written and never asked: `CommissionBook::arriving`
    /// (world/commission_state.h) asks GoTo rows only.
    std::vector<GoToArea> goto_areas;
    /// A Gather's GatheringInteractions (the records design/gathering-records.json lists; from_json refuses a Gather
    /// without any) and the item filter (FNarrativeItemFilter.ItemsIds) of a Collect (a Gather's is kept as written
    /// and never asked); each sorted.
    std::vector<uint64_t> gather_interactions, filter_items;
    /// The objective that follows this one, once this one is done.
    std::optional<CommissionNextObjective> next;
    /// A GoToSteps or InteractSteps row's points, in the order the quest lists them (world/commission_steps.h): `count` of them.
    /// `objective` is the Custom that completes at `count` points. Only those two rows have steps (from_json refuses any other that
    /// lists them), and neither has `goto_areas`. A GoToSteps row has no `markers` of its own: each point's are its; an InteractSteps
    /// row's `markers` are its Custom's circle. Neither has a `next`.
    std::vector<CommissionGoToPoint> steps;
    CommissionReward reward;
    /// Set for a mayoral commission (a NodeModification's NCS commission id): no board of this file offers it, the
    /// node's Mayoral Commission Board does, once the node's mayor bought it.
    std::optional<MayoralCommissionTerms> mayoral;

    /// Whether the row is asked point by point (GoToSteps and InteractSteps): `steps` holds its points.
    bool has_steps() const {
        return type == CommissionObjectiveType::GoToSteps || type == CommissionObjectiveType::InteractSteps;
    }
    /// Whether a kill of the creature spawned from `spawn_record` as the asset `asset` (its
    /// NpcPlacement::definition_guid) counts toward this Kill objective: its record is one of `spawns` and, when the row
    /// lists `assets`, its asset one of them.
    bool credits_kill_of(uint64_t spawn_record, uint64_t asset) const;
    /// Whether one harvest counts toward a Gather: `interaction` is the gathering interaction record of the node
    /// harvested, and the objective lists it. The roll is not asked: one count per harvest (bIncrementCountPerInteraction).
    /// No Artisan Gather row is filter-only (all 52 list interactions), and from_json refuses one.
    bool credits_harvest(uint64_t interaction) const;
    /// The objective at `step` (0, or 1 when `next` is set): its type, TurnIn item and count.
    CommissionObjectiveType type_at(int step) const { return step == 1 && next ? next->type : type; }
    uint64_t item_at(int step) const { return step == 1 && next ? next->item : item; }
    /// What the TurnIn at `step` takes, sorted: its filter's items, or its one item.
    std::vector<uint64_t> turn_in_items_at(int step) const {
        const auto& listed = step == 1 && next ? next->items : turn_in_items;
        if (!listed.empty()) return listed;
        const auto one = item_at(step);
        return one ? std::vector<uint64_t>{one} : std::vector<uint64_t>{};
    }
};

struct CommissionBoardRow {
    std::string id;            // "<place>:<kind>"
    std::string place;         // design/crafting-stations.json's place key
    uint64_t node = 0;         // the place's node: NodePlot, the list's NodeGuid, each quest's NodeId
    uint64_t spawn = 0;
    std::string spawn_name;
    std::string class_path;    // /Game/<package>.<Class>_C
    uint64_t definition = 0;   // t61 CommissionBoard record
    std::string definition_name;
    std::string kind;          // starting_area, artisan
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
    /// Where the position and yaw come from: retail's own placement (a
    /// population set, a capture), or -- `reported` -- a player's report of
    /// where the board is missing, which no retail evidence confirms
    /// (Lionhold's two, R2-7). A reported one stands only when
    /// config/crafting.json's commission_reported_placements says so.
    bool reported = false;
    std::string placement_source;  // what a reported placement rests on
    std::vector<uint64_t> commissions;  // quest ids, in the order the list sends them
};

struct TurnInBoxRow {
    std::string id;            // "<place>:<kind of the board beside it>"
    std::string place;
    uint64_t node = 0;
    uint64_t spawn = 0;
    std::string spawn_name;
    bool legacy = false;       // the legacy box (Aven's End, Briarmoor, the outposts' ArtisanPOI set)
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
    bool reported = false;     // as CommissionBoardRow's
    std::string placement_source;
};

struct CommissionBoardClass {
    uint32_t class_checksum = 181951022u;
    std::string fallback_class_path;
    uint64_t interaction_def = 0;   // ICD_PID_CommissionBoard
    uint64_t input = 0;             // PID_CommissionBoard
    double interact_radius_cm = 360, interact_tolerance_cm = 100;
    uint32_t commissions_per_board = 8, refresh_minutes = 60;
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
};

struct TurnInBoxClass {
    std::string class_path;
    uint32_t class_checksum = 2621181968u, montage_checksum = 1817361632u;
    uint64_t legacy_actor_def = 0, legacy_input = 0;
    uint8_t legacy_mounted_interaction_mode = 2;
    uint64_t actor_def = 0, interaction_def = 0, input = 0;
    double interact_radius_cm = 200, interact_tolerance_cm = 30;
    /// What the box's ICD reaches: the radius and its tolerance (retail's 200 + 30).
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    /// 1.5 m more that this server allows F on a box. Its own allowance, not a retail value, kept for C5's starting-place
    /// boxes: they stand at design/commissions.json's position_cm, and a SnapToGround one's z there is the design's or a
    /// capture's, not the ground's, so a player at the box can stand that much off it (docs/crafting.md C5, "Reach"; it
    /// came in with C5's boxes, 30bc5b2de). A typed node's SnapToGround boxes stand on their node platform
    /// (design/plot-population-ground.json; docs/plot-actors.md "Node boards: heights") and need none of it. C5's boxes
    /// and the nodes' both reach by press_reach_cm(), so they cannot differ.
    static constexpr double kHeightSlackCm = 150.0;
    /// How far F reaches a drop box: reach_cm() and kHeightSlackCm.
    double press_reach_cm() const { return reach_cm() + kHeightSlackCm; }
};

/// The type ids the wire names records by: the quest table's, the
/// objective table's, the reward tables', the item table's (an empty
/// FNCSItemContextWrapper), the leveling types'.
struct CommissionTypes {
    uint64_t quest = 0, objective = 0, reward_table = 0, item = 0, leveling_type = 0;
};

struct CommissionToasts {
    uint64_t started = 0, completed = 0, abandoned = 0;
};

class CommissionCatalog {
public:
    static CommissionCatalog from_json(const nlohmann::json& document);

    /// An absent file is an empty catalog: no board stands, and the server
    /// says so.
    static CommissionCatalog load(const std::filesystem::path& path);

    bool empty() const { return boards_.empty() && boxes_.empty(); }
    const CommissionBoardClass& board_class() const { return board_; }
    const TurnInBoxClass& box_class() const { return box_; }
    const CommissionTypes& types() const { return types_; }
    const CommissionToasts& toasts() const { return toasts_; }
    const std::vector<CommissionBoardRow>& boards() const { return boards_; }
    const std::vector<TurnInBoxRow>& boxes() const { return boxes_; }
    const std::vector<Commission>& commissions() const { return commissions_; }

    const Commission* commission(uint64_t quest) const;
    /// The commission a game master's words name: its quest id, its name,
    /// its title, or a word of either ("bandits", "tin").
    std::vector<const Commission*> named(const std::string& text) const;

private:
    static std::string word(std::string_view text);
    static void check_row(const std::string& what, const std::string& place, const std::string& class_path,
                          std::set<std::string>& ids, std::set<std::pair<std::string, uint64_t>>& spawns,
                          uint64_t spawn);

    CommissionBoardClass board_;
    TurnInBoxClass box_;
    CommissionTypes types_;
    CommissionToasts toasts_;
    std::vector<CommissionBoardRow> boards_;
    std::vector<TurnInBoxRow> boxes_;
    std::vector<Commission> commissions_;
};

}  // namespace aoc::world
