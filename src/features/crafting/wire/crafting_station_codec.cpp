#include "features/crafting/wire/crafting_station_codec.h"

#include "protocol/emit/guid_hex.h"

#include <cstdio>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter CraftingStationCodec::open_ui(const FIntrepidNetworkGUID& station, const RuntimeTaxDetails& tax,
                                          const std::vector<CraftItemState>& states) {
    BunchWriter out;
    out.write_bit(1);
    write_intrepid_guid(out, station);
    RpcParameterWriter writer(out);
    writer.structure([&](BunchWriter& w) { write_runtime_tax_details(w, tax); });
    if (states.empty()) writer.skipped();  // CraftItemStates
    else writer.array(states, [](BunchWriter& w, const CraftItemState& state) { CraftItemStateCodec::write_state(w, state); });
    return out;
}

// Bit-exact against captured_currency_callout_266_{carpentry_f699,tank_f2131}.bin (130 bits).
BunchWriter CraftingStationCodec::currency_callout(uint64_t tier, int64_t delta) {
    BunchWriter out;
    RpcParameterWriter(out).int64(tier).int64(static_cast<uint64_t>(delta));
    return out;
}

// Reads 943's parameters from `pos` to `end` (absolute bit positions) and requires
// that they are consumed exactly. Bit-exact against captured_start_craft_943_*.bin.
StartCraftRequest CraftingStationCodec::read_start_craft(const uint8_t* data, size_t end, size_t pos) {
    RpcParameterReader in(data, end, pos);
    StartCraftRequest out;
    if (in.present()) {
        const auto object_low = in.leaf(32);  // separate statements: evaluation order
        out.station.ObjectId = object_low | (in.leaf(32) << 32);
        out.station.ServerId = static_cast<uint32_t>(in.leaf(32));
        out.station.Randomizer = static_cast<uint32_t>(in.leaf(32));
    }
    if (in.present()) {
        const auto a = static_cast<uint32_t>(in.leaf(32)), b = static_cast<uint32_t>(in.leaf(32)),
                   c = static_cast<uint32_t>(in.leaf(32)), d = static_cast<uint32_t>(in.leaf(32));  // wire order
        out.transaction_id = GuidHex::format({a, b, c, d});
    }
    if (const auto recipe = in.int64()) out.recipe = *recipe;
    out.sub_recipe = in.int64();
    if (const auto quantity = in.int32()) out.quantity = *quantity;
    if (const auto count = in.array_count()) {
        if (*count > CraftItemStateCodec::kMaxGeneral) throw std::invalid_argument("Too many general craft resources");
        for (uint16_t i = 0; i < *count; ++i) {
            CraftResourceSelection selection;
            selection.record_id = in.leaf(64);
            const auto rarities = static_cast<uint16_t>(in.leaf(16));
            if (rarities > CraftItemStateCodec::kMaxRarities) throw std::invalid_argument("Too many rarities in a craft resource");
            for (uint16_t j = 0; j < rarities; ++j) {
                CraftRarityCount entry;
                entry.rarity = static_cast<uint8_t>(in.leaf(4));
                entry.count = static_cast<int32_t>(in.leaf(32));
                entry.from_warehouse = in.leaf(1) != 0;
                selection.rarities.push_back(entry);
            }
            out.general.push_back(std::move(selection));
        }
    }
    for (const char* name : {"Flexible", "Tag", "Fuel"})  // element layouts open
        if (const auto count = in.array_count(); count && *count != 0)
            throw std::invalid_argument(std::string("Unsupported craft ") + name + " resources");
    if (in.present()) out.auto_select = static_cast<uint8_t>(in.leaf(3));
    out.use_exact_items = in.boolean();
    if (in.position() != end) throw std::invalid_argument("Trailing bits after ServerStartCraft parameters");
    return out;
}

}  // namespace aoc::protocol::emit
