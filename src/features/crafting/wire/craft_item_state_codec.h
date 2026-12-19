#pragma once
// FCraftItemState (client type layout) as the processing-station
// RPCs carry it, and the three RPCs around it:
//
//   299 ClientUpdateCraftingStationUI   [1 Station][128-bit guid][1 CraftStates][u16 n][n states]
//   842 ServerSendProcessingStationRequest
//                                       [1 Station][128-bit guid][1 CraftItemState][state]
//                                       [1 RequestType][3 bits EProcessingJobState][bWarehouse 1 bit]
//   192 ClientOpenCraftingStationUI     CraftingStationCodec::open_ui(station, tax, states)
//
// The struct is not flattened into RPC leaves: it goes through the archive form, so every
// array count is a u32 and every bool a 32-bit word. Layout, one line per field, in wire order:
//
//   i64 RecipeId, i64 SubRecipeId, f64 StartTime, f32 Duration, i32 Quantity,
//   u32 n GeneralResources{u64 RecordId, u32 n{u8 Rarity, i32 Count, u32 bFromWarehouse}},
//   u32 n FlexibleResources, u32 n TagResources, FGuid ClientTransactionId, FGuid CraftId,
//   u8 Status, u32 n FuelItems,
//   [only Status == 3 (Complete): u32 n XpRolls{u64 Guid, u64 TypeId, i64 XP},
//                                 u32 n ItemRolls{FItemInstance, ItemInstanceCodec::encode_plain},
//                                 i32 NodeXp, i32 GuildXp, i32 PlayerLevelAtQueue],
//   u32 bUsesExactItems, u8 unnamed (0 in every capture).
//
// Evidence: src/protocol/tools/captured_{update_ui_299,open_ui_192,processing_request_842}_*.bin,
// 11 payloads of 5 captures, each consumed exactly (design generator).
// Flexible and Fuel are 0 in every one of them: their element layouts are not modelled, the
// reader throws when they are non-empty and the writer writes them empty. TagResources uses the
// FCraftingResourceTagCostSelection archive layout (protocol/emit/craft_state_codec.h).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// One FCraftingResourceCostSelection rarity entry (client type layout).
struct CraftRarityCount {
    uint8_t rarity = 0;  // EItemRarity: 4 bits in 943 (docs/crafting-wire.md: width rests on the retail fit), 8 in a CraftItemState
    int32_t count = 0;
    bool from_warehouse = false;
    bool operator==(const CraftRarityCount&) const = default;
};
struct CraftResourceSelection {
    uint64_t record_id = 0;  // the item id
    std::vector<CraftRarityCount> rarities;
    bool operator==(const CraftResourceSelection&) const = default;
};
// One TagResources entry of a 943 or CraftItemState (FCraftingResourceTagCostSelection): the stacks the client chose
// for one tag cost of the recipe, and the cost's tags ("Item.Resource.Processed.Timber"). The plot path gets it from
// CraftingCodec::read_start_craft's CraftTagSelection (protocol/emit/craft_state_codec.h), see StationCraft::begin.
struct StartCraftTagSelection {
    std::vector<CraftResourceSelection> resources;
    std::vector<std::string> tags;
    bool operator==(const StartCraftTagSelection&) const = default;
};

// EProcessingJobState, client type layout.
enum class ProcessingJobState : uint8_t { Reserved = 0, Pending = 1, InProgress = 2, Complete = 3, Claimed = 4, Cancelled = 5 };

// One FXpContainer of XpRolls: the 16 bytes of id and the amount (fixture f424 of the lumbermill claim).
struct CraftXpRoll {
    uint64_t guid = 0;
    uint64_t type_id = 0;
    int64_t xp = 0;
};

struct CraftItemState {
    uint64_t recipe_id = 0;
    uint64_t sub_recipe_id = 0;
    double start_time = 0;  // seconds on the clock the client measures a StartTime against (probe P1, docs/crafting-wire.md "Processing stations"); retail: whole seconds
    float duration = 0;     // seconds
    int32_t quantity = 0;
    std::vector<CraftResourceSelection> general;
    std::vector<StartCraftTagSelection> tags;
    std::string client_transaction_id;  // FGuid as 32 hex characters, empty = the zero guid
    std::string craft_id;               // the same
    uint8_t status = static_cast<uint8_t>(ProcessingJobState::Reserved);
    // Written only when status == Complete:
    std::vector<CraftXpRoll> xp_rolls;
    std::vector<PlainItemWireState> item_rolls;
    int32_t node_xp = 0;
    int32_t guild_xp = 0;
    int32_t player_level_at_queue = 0;
    // bUsesExactItems: 1 in every capture, and the 943 that queued those jobs carries 1 as its last bit too.
    bool uses_exact_items = true;
    uint8_t trailing_byte = 0;  // after bUsesExactItems, 0 in every capture, no SDK field

    static constexpr uint8_t kComplete = static_cast<uint8_t>(ProcessingJobState::Complete);
};

// `ServerSendProcessingStationRequest` (842) parameters.
struct ProcessingRequest {
    FIntrepidNetworkGUID station;
    CraftItemState state;
    uint8_t request_type = 0;  // EProcessingJobState, 3 bits (MAX = 7); 4 = Claimed in every claim
    bool warehouse = false;
};

class CraftItemStateCodec {
public:
    // `ClientUpdateCraftingStationUI`, net_function_table.inc:272 + 27 (kAoCPlayerControllerFunctions
    // base, as kOpenUiField's row 165 -> 192).
    static constexpr uint32_t kUpdateUiField = 299;
    // `ServerSendProcessingStationRequest`, net_function_table.inc:815 + 27.
    static constexpr uint32_t kProcessingRequestField = 842;

    // sanity bounds, shared with CraftingStationCodec::read_start_craft; retail shows up to 5 general entries, 2 rarities, 2 xp rolls and 2 item rolls.
    // kMaxRarities counts (rarity, from_warehouse) entries, not rarities: a resource drawn from seven rarities in both the bags and the
    // warehouse is 14. At 7, a job the plot station's 943 queued (CraftingCodec::read_start_craft takes 64 a resource) was stored and then
    // skipped by every load, "Too many rarities in a CraftItemState", and the jobs behind it waited on it unseen (2026-10-28, #449).
    static constexpr uint32_t kMaxGeneral = 16;
    static constexpr uint32_t kMaxRarities = 64;
    static constexpr uint32_t kMaxRolls = 64;
    // The stacks one tag cost is filled from: CraftingCodec::read_start_craft takes 64 (its kMaxEntries), so a plot station's 943
    // could queue a job whose Timber cost named 17 or more stacks, which kMaxGeneral's 16 then skipped at every load, "Too many
    // tag resource entries in a CraftItemState" (live 2026-11-14 19:10 UTC, as #449 was for the rarities).
    static constexpr uint32_t kMaxTagResources = 64;

    // The archive-form struct alone (no present bit); what 192 and 299 write per element.
    static void write_state(BunchWriter& out, const CraftItemState& state);
    // Reads one state from `pos`; `pos` advances past it. Throws std::invalid_argument on
    // truncated or unsupported input.
    static CraftItemState read_state(const uint8_t* data, size_t end, size_t& pos);

    // 299: an empty vector writes CraftStates as omitted.
    static BunchWriter update_ui(const FIntrepidNetworkGUID& station, const std::vector<CraftItemState>& states);
    // Reads 299's parameters from `pos` to `end` and requires them consumed exactly.
    static std::vector<CraftItemState> read_update_ui(const uint8_t* data, size_t end, size_t pos,
                                                      FIntrepidNetworkGUID* station = nullptr);

    // 842: reads its parameters from `pos` to `end` (absolute bit positions) and requires them
    // consumed exactly. Bit-exact against captured_processing_request_842_*.bin.
    static ProcessingRequest read_processing_request(const uint8_t* data, size_t end, size_t pos);
    static BunchWriter processing_request(const ProcessingRequest& request);
};

}  // namespace aoc::protocol::emit
