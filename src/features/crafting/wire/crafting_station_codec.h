#pragma once
// Opening a crafting station's window: the client interacts with the
// station's InteractableComponent (pawn field 78, read by
// `HomeAttunementCodec::read_interact`) and the server answers on the
// controller with `AAoCPlayerController::ClientOpenCraftingStationUI`
// (docs/plot-actors.md, "Interacting with a station").
//
// Retail, `pcaps/wire fixture-main/artisan/crafting/undefined/
// aoc_tank_crafting_20260208_230629.pcap` (gitignored):
//
//   f106  C>S  pawn ch68, reliable seq 570, 188 bits: 78 on IC 1017372/11/820782807
//              (the station actor 1017370 + 2), Counter 2, ZoneID not written
//   f111  S>C  ch3, reliable seq 473, 337 bits: 192, 293 parameter bits:
//
//     [1 CraftingStation][128-bit FIntrepidNetworkGUID 1017370/11/820782807]
//     [1 TaxDetails]      FRuntimeTaxDetails flattened (structs.hpp:20379-20389):
//                         [i64 TaxDetailRecordId][i32 FlatRateAmount]
//                         [f32 TaxPercent][f32 OwningNodeTaxPercent]
//                         [bIsUnlocked 1 bit][bUseOverride 1 bit]
//     [0 CraftItemStates] not written when empty, the receiver keeps its default;
//                         a processing station carries its jobs, [1][u16 n][CraftItemState...]
//
// Parameter order is GameSystemsPlugin_parameters.hpp:10003-10009. 1 + 128 +
// 1 + 64 + 32 + 32 + 32 + 1 + 1 + 1 = 293. `test_crafting_station_codec`
// holds both frames bit for bit.
#include "features/crafting/wire/craft_item_state_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/emit/runtime_tax_details.h"

#include <bit>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// `AAoCPlayerController::ServerStartCraft` parameters (GameSystemsPlugin_parameters.hpp:20391-20410;
// layout docs/crafting-wire.md). Flexible / Tag / Fuel are not modelled: the reader throws when
// they are non-empty (element layout open, docs/crafting-wire.md "Open").
struct StartCraftRequest {
    FIntrepidNetworkGUID station;
    std::string transaction_id;  // ClientTransactionId FGuid, 32 hex characters ("" = the zero guid)
    uint64_t recipe = 0;
    std::optional<uint64_t> sub_recipe;
    int32_t quantity = 0;
    std::vector<CraftResourceSelection> general;
    std::vector<StartCraftTagSelection> tags;  // not read by CraftingStationCodec (below); StationCraft::begin fills it
    std::optional<uint8_t> auto_select;  // EAutoSelectInventoryBehavior, 3 bits
    bool use_exact_items = false;
};

class CraftingStationCodec {
public:
    // `ClientOpenCraftingStationUI`, kAoCPlayerControllerFunctions (base 117),
    // net_function_table.inc:165 -> 192 (protocol notes:592); f111
    // reads 192 against the controller's field max.
    static constexpr uint32_t kOpenUiField = 192;

    // `ServerStartCraft`, net_function_table.inc:916 (protocol notes:595).
    static constexpr uint32_t kStartCraftField = 943;
    // `ClientShowCurrencyCallout(int64 TierDef, int64 Delta)`, classes.hpp:11350;
    // docs/npc-interaction-vendor-quest.md:382.
    static constexpr uint32_t kCurrencyCalloutField = 266;
    // The Money tier a StandardCurrencyCost is paid in: 266's TierDef in the processing claims and queues
    // (~/.local/share/aoc-re-exports/2026-09-30-processing/NOTES.md: "266 (tier 0x5429e40f5d650000 ...)"),
    // the same tier as Crafting_T1's in reference wire vector.
    static constexpr uint64_t kStandardCurrencyTier = 0x5429e40f5d650000ULL;

    // What retail sent in f111 at a Kal Torhum station (the captures' reference; the server sends the node's own
    // entry, NodeTaxes::station_tax, docs/node-taxes.md). Source unknown: no
    // design record with id 0x5429e6d0a8470000 is in design/ (searched hex
    // and decimal). TaxPercent is the captured word 0x3dcccccc, one ulp under
    // 0.1f (0x3dcccccd); OwningNodeTaxPercent 0x3f428f5c is 0.76f.
    static constexpr RuntimeTaxDetails kRetailKalTorhumTax{
        static_cast<int64_t>(0x5429e6d0a8470000ULL), 0, std::bit_cast<float>(0x3dccccccu),
        std::bit_cast<float>(0x3f428f5cu), true, true};

    // ClientOpenCraftingStationUI's parameters. `states` are the player's processing jobs at the
    // station (CraftItemStateCodec); empty writes CraftItemStates as omitted, the crafting station's
    // f111 (docs above). Bit-exact against captured_open_ui_192_lumbermill_{inprogress_f169,complete_f121}.bin.
    static BunchWriter open_ui(const FIntrepidNetworkGUID& station, const RuntimeTaxDetails& tax,
                               const std::vector<CraftItemState>& states = {});

    // Bit-exact against captured_currency_callout_266_{carpentry_f699,tank_f2131}.bin (130 bits).
    static BunchWriter currency_callout(uint64_t tier, int64_t delta);

    // Reads 943's parameters from `pos` to `end` (absolute bit positions) and requires
    // that they are consumed exactly. Bit-exact against captured_start_craft_943_*.bin.
    static StartCraftRequest read_start_craft(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::protocol::emit
