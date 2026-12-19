#pragma once
// ============================================================================
//  protocol/emit/crafting_codec.h
//
//  The RPCs of a craft at a station (docs/trading.md "M6 as built";
//  design generator section 2, decoded by d_192.py and
//  d_943.py, which write every captured one back bit for bit; 174 and 696
//  from docs/crafting.md "C0 as built"):
//
//    S>C controller 192 ClientOpenCraftingStationUI -- the answer to F on a
//        station's interactable: the station actor and the tax the fee is
//        charged by. 293 bits in both captures (CoA CRAFT pkt59, lumber
//        pkt137):
//
//          [1][u64 station ObjectId][u32 ServerId][u32 Randomizer]
//          [1] FRuntimeTaxDetails, members packed (runtime_tax_details.h):
//              [i64 TaxDetailRecordId][i32 FlatRateAmount][f32 TaxPercent]
//              [f32 OwningNodeTaxPercent][bIsUnlocked][bUseOverride]
//          [b] CraftItemStates   [u16 n] n x FCraftItemState (craft_state_codec.h):
//              this player's jobs at a processing station, none elsewhere
//              (claim pkt64, 4069 bits: one Complete; bagkindo pkt67: one
//              InProgress, one Pending; docs/crafting.md C3)
//
//    C>S controller 943 ServerStartCraft -- the player presses Craft. Every
//        non-bool parameter behind a presence bit, a generic TArray's count
//        a u16, TagResources' elements a native NetSerialize through an
//        FArchive (i32 counts, u8 rarity, u32 bools, FStrings):
//
//          [1] CraftingStation          the station ACTOR, u64/u32/u32
//          [1] ClientTransactionId      FGuid A B C D -> the crate Add's GUID
//          [1] RecipeId                 u64
//          [b] SubRecipeId              u64 (clear in every capture)
//          [1] Quantity                 u32 (1 in every capture)
//          [b] GeneralResources  [u16 n] { u64 item, [u16 m] { Rarity:4,
//                                          i32 Count, bFromWarehouse:1 } }
//          [b] FlexibleResources        the same element
//          [b] TagResources      [u16 n] { i32 r, r x { u64 item, i32 m,
//                                          m x { u8 Rarity, i32 Count,
//                                          u32 bFromWarehouse } },
//                                          i32 t, t x FString }
//          [0] FuelItems                (clear in every capture; refused)
//          [b] AutoSelectInventoryBehavior  3 bits
//          [b] bUseExactItems           its value alone
//
//        A FastCrafting station makes ONE unit per 943, whatever its
//        Quantity: the client sends the next 943 itself when the unit's Add
//        (carrying the 943's transaction GUID) arrives, with Quantity the
//        units still to make (OnCraftComplete protocol-ref; docs/crafting.md
//        section 3.3).
//
//    S>C controller 174 ClientInterruptCraft -- no parameters (0 bits). The
//        client, when its window's station is a FastCraftingActor, forgets
//        the craft it started (protocol-ref zeroes the station's units left);
//        without it every later Craft is refused locally, "You are already
//        crafting an item", until the window is closed. Every refused 943
//        answers with it (design generator/
//        exe_evidence_verify.json; in no capture).
//
//    C>S controller 696 ServerInterruptStationCraft -- the window closed with
//        a craft under way (protocol-ref sends 174 to itself, then this):
//
//          [1] CraftingStation          the station ACTOR, u64/u32/u32
//
//  The fee, a unit, is retail's cost function (ACraftingStationBase
//  protocol-ref; docs/crafting.md section 1 and "C0 as built"):
//
//      unit_fee = u + RoundToInt(max(u x TaxPercent + FlatRateAmount, 0))
//
//  in double, with TaxPercent the 192's float; a job of N units is N of them.
//  OwningNodeTaxPercent only splits the tax between the node's owner and the
//  rest; it never lowers it. It fits every one of retail's 37 captured
//  charges that paid the full rate, and none of the others paid more
//  (design generator): some characters pay a
//  rate of their own, below the station's. fee() is the reading this server
//  had before, kept as a record: it fits CoA's 87 for 80 Glint, a discounted
//  character's.
//
//  TaxPercent goes out as retail's bits: 0.1 as 0x3dcccccc, the largest
//  float not above it, not 0x3dcccccd (0.1f, just above), which charges 6
//  instead of 5 for a Processing_T1 unit and 248 instead of 247 for a
//  construction crate.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/craft_state_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/runtime_tax_details.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// ServerStartCraft's parameters.
struct StartCraft {
    std::optional<FIntrepidNetworkGUID> station;
    std::optional<std::array<uint32_t, 4>> transaction;
    uint64_t recipe = 0;
    uint64_t sub_recipe = 0;
    uint32_t quantity = 0;
    std::vector<StationCraftResourceSelection> general, flexible;
    std::vector<CraftTagSelection> tags;
    std::optional<uint8_t> auto_select;
    bool use_exact = false;
    bool operator==(const StartCraft& other) const {
        const auto same_station = station.has_value() == other.station.has_value() &&
            (!station || (station->ObjectId == other.station->ObjectId && station->ServerId == other.station->ServerId &&
                          station->Randomizer == other.station->Randomizer));
        return same_station && transaction == other.transaction && recipe == other.recipe &&
               sub_recipe == other.sub_recipe && quantity == other.quantity && general == other.general &&
               flexible == other.flexible && tags == other.tags && auto_select == other.auto_select &&
               use_exact == other.use_exact;
    }
};
struct OpenStationUi {
    FIntrepidNetworkGUID station;
    RuntimeTaxDetails tax;
    std::vector<StationCraftItemState> states;
};
/// ServerInterruptStationCraft's one parameter: the station, or none.
struct InterruptStationCraft {
    std::optional<FIntrepidNetworkGUID> station;
};

class CraftingCodec {
public:
    // AAoCPlayerController's own field indices (net/rpc/net_function_table.inc,
    // kPlayerControllerBase + position; test_crafting_codec checks them).
    static constexpr uint32_t kClientInterruptCraft = 174;
    static constexpr uint32_t kClientOpenCraftingStationUI = 192;
    static constexpr uint32_t kServerInterruptStationCraft = 696;
    static constexpr uint32_t kServerStartCraft = 943;
    /// TaxDefaultValue (CacheDB t320), the record both captured 192s name.
    static constexpr int64_t kTaxDefaultValue = 0x5429e6d0a8470000LL;

    /// `states`: the player's jobs at a processing station (docs/crafting.md
    /// C3); none, and the array's presence bit is clear, as retail's open of
    /// a station with no job (proc_192_open_empty_copper_ingot_pkt54, 293 bits).
    static BunchWriter open_station_ui_parameters(const FIntrepidNetworkGUID& station, const RuntimeTaxDetails& tax,
                                                  const std::vector<StationCraftItemState>& states = {}) {
        BunchWriter out;
        out.write_bit(1);
        write_intrepid_guid(out, station);
        out.write_bit(1);
        write_runtime_tax_details(out, tax);
        CraftStateCodec::write_states(out, states);
        return out;
    }

    /// 192 read back, for the test and a log: nothing unless it is the shape
    /// `open_station_ui_parameters` writes, to its last bit.
    static std::optional<OpenStationUi> read_open_station_ui(const uint8_t* data, size_t data_len, size_t position,
                                                             uint64_t bits) {
        Reader in{data, data_len, position, position + static_cast<size_t>(bits)};
        OpenStationUi out;
        if (in.take(1).value_or(0) != 1 || !in.guid(out.station)) return std::nullopt;
        if (in.take(1).value_or(0) != 1) return std::nullopt;
        const auto record = in.take(64), flat = in.take(32), tax = in.take(32), owning = in.take(32),
                   unlocked = in.take(1), override_ = in.take(1);
        if (!record || !flat || !tax || !owning || !unlocked || !override_) return std::nullopt;
        out.tax.record = static_cast<int64_t>(*record);
        out.tax.flat_rate = static_cast<int32_t>(static_cast<uint32_t>(*flat));
        out.tax.tax_percent = std::bit_cast<float>(static_cast<uint32_t>(*tax));
        out.tax.owning_node_tax_percent = std::bit_cast<float>(static_cast<uint32_t>(*owning));
        out.tax.unlocked = *unlocked != 0;
        out.tax.use_override = *override_ != 0;
        auto states = CraftStateCodec::read_states(in);
        if (!states || in.pos != in.end) return std::nullopt;
        out.states = std::move(*states);
        return out;
    }

    /// One unit's fee at a station whose 192 sent `tax`, in the fee's own
    /// currency: u + RoundToInt(max(u x TaxPercent + FlatRateAmount, 0)), in
    /// double (RoundToInt: floor(x + 0.5)). N units cost N of these.
    static uint64_t unit_fee(uint64_t base, const RuntimeTaxDetails& tax) {
        const double levied = static_cast<double>(base) * static_cast<double>(tax.tax_percent) +
                              static_cast<double>(tax.flat_rate);
        const double rounded = std::floor((levied > 0 ? levied : 0.0) + 0.5);
        return base + static_cast<uint64_t>(rounded);
    }

    /// The TaxPercent a 192 sends for a configured rate: the largest float not
    /// above it, as retail's (0.1 -> 0x3dcccccc).
    static float wire_tax_percent(double percent) {
        if (!(percent > 0)) return 0.0f;
        float out = static_cast<float>(percent);
        if (static_cast<double>(out) > percent) out = std::nextafter(out, 0.0f);
        return out;
    }

    /// The fee as this server read it before (M6, before docs/crafting.md
    /// C0): floor(base x (1 + TaxPercent x (1 - OwningNodeTaxPercent))). Not
    /// retail's rule (unit_fee is); it fits CoA's 80 -> 87, whose character
    /// paid a rate of its own. Kept as that record.
    static uint64_t fee(uint64_t base, const RuntimeTaxDetails& tax) {
        const double mult = 1.0 + static_cast<double>(tax.tax_percent) *
                                      (1.0 - static_cast<double>(tax.owning_node_tax_percent));
        const double charged = std::floor(static_cast<double>(base) * mult + static_cast<double>(tax.flat_rate));
        return charged > 0 ? static_cast<uint64_t>(charged) : 0;
    }

    /// 943 read: nothing when it runs past its bits, carries FuelItems, or
    /// holds more than a craft could name.
    static std::optional<StartCraft> read_start_craft(const uint8_t* data, size_t data_len, size_t position,
                                                      uint64_t bits) {
        Reader in{data, data_len, position, position + static_cast<size_t>(bits)};
        StartCraft out;
        const auto present = [&]() { return in.take(1); };
        auto bit = present();
        if (!bit) return std::nullopt;
        if (*bit) {
            FIntrepidNetworkGUID station;
            if (!in.guid(station)) return std::nullopt;
            out.station = station;
        }
        if (!(bit = present())) return std::nullopt;
        if (*bit) {
            std::array<uint32_t, 4> words{};
            for (auto& word : words) {
                const auto value = in.take(32);
                if (!value) return std::nullopt;
                word = static_cast<uint32_t>(*value);
            }
            out.transaction = words;
        }
        for (auto* field : {&out.recipe, &out.sub_recipe}) {
            if (!(bit = present())) return std::nullopt;
            if (*bit) {
                const auto value = in.take(64);
                if (!value) return std::nullopt;
                *field = *value;
            }
        }
        if (!(bit = present())) return std::nullopt;
        if (*bit) {
            const auto value = in.take(32);
            if (!value) return std::nullopt;
            out.quantity = static_cast<uint32_t>(*value);
        }
        for (auto* list : {&out.general, &out.flexible}) {
            if (!(bit = present())) return std::nullopt;
            if (!*bit) continue;
            const auto count = in.take(16);
            if (!count || *count > kMaxEntries) return std::nullopt;
            for (uint64_t i = 0; i < *count; ++i) {
                StationCraftResourceSelection selection;
                const auto item = in.take(64), costs = in.take(16);
                if (!item || !costs || *costs > kMaxEntries) return std::nullopt;
                selection.item = *item;
                for (uint64_t c = 0; c < *costs; ++c) {
                    const auto rarity = in.take(4), amount = in.take(32), warehouse = in.take(1);
                    if (!rarity || !amount || !warehouse) return std::nullopt;
                    selection.costs.push_back({static_cast<uint8_t>(*rarity),
                                               static_cast<int32_t>(static_cast<uint32_t>(*amount)), *warehouse != 0});
                }
                list->push_back(std::move(selection));
            }
        }
        if (!(bit = present())) return std::nullopt;
        if (*bit) {
            const auto count = in.take(16);
            if (!count || *count > kMaxEntries) return std::nullopt;
            for (uint64_t i = 0; i < *count; ++i) {
                CraftTagSelection selection;
                const auto resources = in.count32();
                if (!resources) return std::nullopt;
                for (uint32_t r = 0; r < *resources; ++r) {
                    StationCraftResourceSelection resource;
                    const auto item = in.take(64);
                    const auto costs = in.count32();
                    if (!item || !costs) return std::nullopt;
                    resource.item = *item;
                    for (uint32_t c = 0; c < *costs; ++c) {
                        const auto rarity = in.take(8), amount = in.take(32), warehouse = in.take(32);
                        if (!rarity || !amount || !warehouse) return std::nullopt;
                        resource.costs.push_back({static_cast<uint8_t>(*rarity),
                                                  static_cast<int32_t>(static_cast<uint32_t>(*amount)),
                                                  *warehouse != 0});
                    }
                    selection.resources.push_back(std::move(resource));
                }
                const auto tags = in.count32();
                if (!tags) return std::nullopt;
                for (uint32_t t = 0; t < *tags; ++t) {
                    const auto tag = in.fstring();
                    if (!tag) return std::nullopt;
                    selection.tags.push_back(*tag);
                }
                out.tags.push_back(std::move(selection));
            }
        }
        if (!(bit = present()) || *bit) return std::nullopt;  // FuelItems: none captured, none read
        if (!(bit = present())) return std::nullopt;
        if (*bit) {
            const auto behaviour = in.take(3);
            if (!behaviour) return std::nullopt;
            out.auto_select = static_cast<uint8_t>(*behaviour);
        }
        if (!(bit = present())) return std::nullopt;
        out.use_exact = *bit != 0;
        if (in.pos != in.end) return std::nullopt;
        return out;
    }

    /// 943 written: what the test holds the reader to, retail's bits.
    static BunchWriter start_craft_parameters(const StartCraft& craft) {
        BunchWriter out;
        out.write_bit(craft.station.has_value());
        if (craft.station) write_intrepid_guid(out, *craft.station);
        out.write_bit(craft.transaction.has_value());
        if (craft.transaction)
            for (const auto word : *craft.transaction) out.write_uint32(word);
        out.write_bit(craft.recipe != 0);
        if (craft.recipe) out.write_uint64(craft.recipe);
        out.write_bit(craft.sub_recipe != 0);
        if (craft.sub_recipe) out.write_uint64(craft.sub_recipe);
        out.write_bit(craft.quantity != 0);
        if (craft.quantity) out.write_uint32(craft.quantity);
        for (const auto* list : {&craft.general, &craft.flexible}) {
            out.write_bit(!list->empty());
            if (list->empty()) continue;
            out.write_uint16(static_cast<uint16_t>(list->size()));
            for (const auto& selection : *list) {
                out.write_uint64(selection.item);
                out.write_uint16(static_cast<uint16_t>(selection.costs.size()));
                for (const auto& cost : selection.costs) {
                    out.write_bits(cost.rarity, 4);
                    out.write_int32(cost.count);
                    out.write_bit(cost.from_warehouse);
                }
            }
        }
        out.write_bit(!craft.tags.empty());
        if (!craft.tags.empty()) {
            out.write_uint16(static_cast<uint16_t>(craft.tags.size()));
            for (const auto& selection : craft.tags) {
                out.write_int32(static_cast<int32_t>(selection.resources.size()));
                for (const auto& resource : selection.resources) {
                    out.write_uint64(resource.item);
                    out.write_int32(static_cast<int32_t>(resource.costs.size()));
                    for (const auto& cost : resource.costs) {
                        out.write_uint8(cost.rarity);
                        out.write_int32(cost.count);
                        out.write_uint32(cost.from_warehouse ? 1 : 0);
                    }
                }
                out.write_int32(static_cast<int32_t>(selection.tags.size()));
                for (const auto& tag : selection.tags) {
                    out.write_int32(static_cast<int32_t>(tag.size() + 1));
                    for (const char c : tag) out.write_uint8(static_cast<uint8_t>(c));
                    out.write_uint8(0);
                }
            }
        }
        out.write_bit(0);  // FuelItems
        out.write_bit(craft.auto_select.has_value());
        if (craft.auto_select) out.write_bits(*craft.auto_select, 3);
        out.write_bit(craft.use_exact);
        return out;
    }

    /// A transaction GUID as the 236's `transaction_ids` names it: 32 hex
    /// characters, A to D.
    static std::string transaction_hex(const std::array<uint32_t, 4>& words) {
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        for (const auto word : words)
            for (int shift = 28; shift >= 0; shift -= 4) out.push_back(kHex[(word >> shift) & 0xF]);
        return out;
    }

    /// 174 ClientInterruptCraft's parameters: none.
    static BunchWriter interrupt_craft_parameters() { return BunchWriter{}; }

    /// 696 read: the station the window closed on, or no station; nothing
    /// when it is not that shape to its last bit.
    static std::optional<InterruptStationCraft> read_interrupt_station_craft(const uint8_t* data, size_t data_len,
                                                                             size_t position, uint64_t bits) {
        Reader in{data, data_len, position, position + static_cast<size_t>(bits)};
        InterruptStationCraft out;
        const auto present = in.take(1);
        if (!present) return std::nullopt;
        if (*present) {
            FIntrepidNetworkGUID station;
            if (!in.guid(station)) return std::nullopt;
            out.station = station;
        }
        if (in.pos != in.end) return std::nullopt;
        return out;
    }

    /// 696 written, what the test holds the reader to.
    static BunchWriter interrupt_station_craft_parameters(const InterruptStationCraft& interrupt) {
        BunchWriter out;
        out.write_bit(interrupt.station.has_value());
        if (interrupt.station) write_intrepid_guid(out, *interrupt.station);
        return out;
    }

private:
    static constexpr uint64_t kMaxEntries = 64;
    using Reader = craft_wire::Reader;
};

}  // namespace aoc::protocol::emit
