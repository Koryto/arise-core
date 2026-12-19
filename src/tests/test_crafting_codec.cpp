// A craft at a station on the wire (protocol/emit/crafting_codec.h,
// docs/trading.md "M6 as built"), held bit for bit against every retail one
// the research cut out of the captures (design generator,
// manifest.json):
//
//   * 192 ClientOpenCraftingStationUI, CoA CRAFT pkt59 and lumber pkt137:
//     written from its read values to the last bit, and the fee both charged
//     after it (80 -> 87, pkt1122; 225 -> 247, pkt990) from its tax;
//   * FRuntimeTaxDetails, the struct the 192, the 238 and the fee share: all
//     zero by default (the SDK's ZeroConstructor members), its 162 bits
//     written bool by bool;
//   * the fee rule (CraftingCodec::unit_fee, docs/crafting.md "C0 as
//     built") against the plan's vectors and every captured charge in
//     design generator, and
//     TaxPercent 0.1 sent as retail's 0x3dcccccc;
//   * 943 ServerStartCraft, CoA CRAFT pkt948, tank170313 pkt339 and lumber
//     pkt714: read, every field checked, and written back to the last bit;
//   * the 78 on the station's interactable (CoA pkt49): its actor + 2, no
//     ZoneID;
//   * 174 ClientInterruptCraft, no parameters, and 696
//     ServerInterruptStationCraft read and written back, against the wire
//     lane's fixtures (design generator; from the exe, in no
//     capture -- docs/crafting.md "C0 as built");
//   * the four RPC indices against the client's own function table.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/rpc/net_function_table.h"
#include "protocol/emit/crafting_codec.h"
#include "protocol/emit/home_attunement_codec.h"

#include <nlohmann/json.hpp>

#include <bit>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

using namespace aoc::protocol::emit;

namespace {

struct Bits {
    std::vector<uint8_t> bytes;
    size_t count = 0;
};

Bits read_bits_at(const std::string& path) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + path);
    assert(in && "fixture missing");
    Bits out;
    char c;
    while (in.get(c)) {
        if (c != '0' && c != '1') continue;
        if (out.count % 8 == 0) out.bytes.push_back(0);
        if (c == '1') out.bytes.back() |= static_cast<uint8_t>(1u << (out.count % 8));
        ++out.count;
    }
    return out;
}
/// The trade stations' fixtures (design generator).
Bits read_bit_text(const std::string& name) { return read_bits_at("/tools/re/trading/stations/fixtures/" + name); }
/// The crafting research's, by their path under design generator.
Bits read_crafting(const std::string& path) { return read_bits_at("/tools/re/crafting/" + path); }

void same_bits(const char* what, const BunchWriter& written, const Bits& retail) {
    if (written.bit_pos() != retail.count) {
        std::fprintf(stderr, "[FAIL] %s: %zu bits written, %zu captured\n", what, written.bit_pos(), retail.count);
        assert(false);
    }
    for (size_t i = 0; i < retail.count; ++i)
        if (((written.data()[i >> 3] >> (i & 7)) & 1) != ((retail.bytes[i >> 3] >> (i & 7)) & 1)) {
            std::fprintf(stderr, "[FAIL] %s: bit %zu differs\n", what, i);
            assert(false);
        }
}

StartCraft read_943(const char* file) {
    const auto bits = read_bit_text(file);
    const auto craft = CraftingCodec::read_start_craft(bits.bytes.data(), bits.bytes.size(), 0, bits.count);
    assert(craft && "a 943 the codec cannot read");
    same_bits(file, CraftingCodec::start_craft_parameters(*craft), bits);
    return *craft;
}

}  // namespace

int main() {
    using aoc::net::rpc::NetFunctionTable;
    assert(NetFunctionTable::index_of("ClientOpenCraftingStationUI", NetFunctionTable::Cache::Controller) ==
           CraftingCodec::kClientOpenCraftingStationUI);
    assert(NetFunctionTable::index_of("ServerStartCraft", NetFunctionTable::Cache::Controller) ==
           CraftingCodec::kServerStartCraft);
    assert(NetFunctionTable::index_of("ClientInterruptCraft", NetFunctionTable::Cache::Controller) ==
           CraftingCodec::kClientInterruptCraft);
    assert(NetFunctionTable::index_of("ServerInterruptStationCraft", NetFunctionTable::Cache::Controller) ==
           CraftingCodec::kServerInterruptStationCraft);

    // ---- 174 and 696: a refused craft, a window closed mid-craft -----------
    {
        // 174 has no parameters: an empty payload, as the fixture.
        const auto interrupt = read_crafting("wire/fixtures/synthetic_174_client_interrupt_craft.bits");
        assert(interrupt.count == 0);
        same_bits("174", CraftingCodec::interrupt_craft_parameters(), interrupt);

        // 696: [1][the station actor], 129 bits.
        const auto closed = read_crafting("wire/fixtures/synthetic_696_server_interrupt_station_craft.bits");
        const auto read =
            CraftingCodec::read_interrupt_station_craft(closed.bytes.data(), closed.bytes.size(), 0, closed.count);
        assert(read && read->station && closed.count == 129);
        assert(read->station->ObjectId == 97494 && read->station->ServerId == 70 &&
               read->station->Randomizer == 4169808564u);
        same_bits("696", CraftingCodec::interrupt_station_craft_parameters(*read), closed);
        // No station is one bit; one bit short, or one over, is not a 696.
        const auto none = CraftingCodec::interrupt_station_craft_parameters({});
        assert(none.bit_pos() == 1);
        const auto no_station = CraftingCodec::read_interrupt_station_craft(none.data(), none.byte_size(), 0, 1);
        assert(no_station && !no_station->station);
        assert(!CraftingCodec::read_interrupt_station_craft(closed.bytes.data(), closed.bytes.size(), 0,
                                                            closed.count - 1));
        auto longer = closed;
        longer.bytes.push_back(0);
        assert(!CraftingCodec::read_interrupt_station_craft(longer.bytes.data(), longer.bytes.size(), 0,
                                                            closed.count + 1));
    }

    // ---- 192: the station and its tax, 293 bits ----------------------------
    {
        const auto coa = read_bit_text("craft_192_open_station_ui_coa_pkt59.bits");
        const auto ui = CraftingCodec::read_open_station_ui(coa.bytes.data(), coa.bytes.size(), 0, coa.count);
        assert(ui && coa.count == 293);
        assert(ui->station.ObjectId == 30834 && ui->station.ServerId == 11 && ui->station.Randomizer == 1490767946u);
        assert(ui->tax.record == CraftingCodec::kTaxDefaultValue && ui->tax.flat_rate == 0);
        // Retail's TaxPercent is 0x3dcccccc, one ulp under 0.1f: a computed
        // value, kept as it came.
        assert(std::bit_cast<uint32_t>(ui->tax.tax_percent) == 0x3dccccccu && ui->tax.unlocked && ui->tax.use_override);
        assert(ui->tax.owning_node_tax_percent > 0.0475f && ui->tax.owning_node_tax_percent < 0.0476f);
        same_bits("192 CoA pkt59", CraftingCodec::open_station_ui_parameters(ui->station, ui->tax), coa);
        // The Market crate's fee, 80 Glint, charged 87 (pkt1122): the old
        // reading fits it, kept as the record. Retail's rule charges 88 at
        // the station's full rate; that character paid a rate of its own.
        assert(CraftingCodec::fee(80, ui->tax) == 87);
        assert(CraftingCodec::unit_fee(80, ui->tax) == 88);

        const auto lumber = read_bit_text("craft_192_open_station_ui_lumber_pkt137.bits");
        const auto site = CraftingCodec::read_open_station_ui(lumber.bytes.data(), lumber.bytes.size(), 0, lumber.count);
        assert(site && site->station.ObjectId == 25050 && std::bit_cast<uint32_t>(site->tax.tax_percent) == 0x3dccccccu);
        same_bits("192 lumber pkt137", CraftingCodec::open_station_ui_parameters(site->station, site->tax), lumber);
        // The construction crate's fee, 225 copper, charged 247 (pkt990).
        assert(CraftingCodec::fee(225, site->tax) == 247);
        assert(CraftingCodec::unit_fee(225, site->tax) == 247);

        // This server's own: config/trade.json's 0.1 goes out as retail's
        // bits, and the starter crate's 100 copper is 110 by them, 100 with
        // no tax.
        RuntimeTaxDetails ours{CraftingCodec::kTaxDefaultValue, 0, CraftingCodec::wire_tax_percent(0.1), 0.0f, true,
                               true};
        assert(std::bit_cast<uint32_t>(ours.tax_percent) == 0x3dccccccu);
        assert(CraftingCodec::unit_fee(100, ours) == 110);  // 100 + floor(9.9999994 + 0.5)
        assert(CraftingCodec::unit_fee(225, ours) == 247);  // 225 + floor(22.4999987 + 0.5)
        ours.tax_percent = CraftingCodec::wire_tax_percent(0);
        assert(ours.tax_percent == 0.0f && CraftingCodec::unit_fee(100, ours) == 100);
        // One bit short is not a 192.
        assert(!CraftingCodec::read_open_station_ui(coa.bytes.data(), coa.bytes.size(), 0, coa.count - 1));
    }

    // ---- FRuntimeTaxDetails: the one struct of the 192, the 238 and the fee ---
    {
        // Every member is ZeroConstructor in the SDK (client type layout): a default struct is
        // all zero, the bools too. Retail's 192s carry 1, 1 (pkt59 above), so a station sets both itself
        // (crafting_stations.inl station_tax, pinned by test_atomic_call_sites).
        const RuntimeTaxDetails nothing{};
        assert(nothing.record == 0 && nothing.flat_rate == 0 && nothing.tax_percent == 0.0f &&
               nothing.owning_node_tax_percent == 0.0f);
        assert(!nothing.unlocked && !nothing.use_override);
        // Written after the parameter's own bit: 64 + 32 + 32 + 32 + 1 + 1 = 162 bits, all zero for a default
        // struct, and the bools the last two (bit 160 and 161, +0x14 and +0x15).
        const auto written = [](const RuntimeTaxDetails& tax) {
            BunchWriter out;
            write_runtime_tax_details(out, tax);
            return out;
        };
        const auto with_last_byte = [](uint8_t value) {
            Bits expected{std::vector<uint8_t>(21, 0), 162};
            expected.bytes[20] = value;
            return expected;
        };
        same_bits("a default tax", written(nothing), with_last_byte(0));
        RuntimeTaxDetails unlocked_only, override_only;
        unlocked_only.unlocked = true;
        override_only.use_override = true;
        same_bits("bIsUnlocked alone", written(unlocked_only), with_last_byte(1));
        same_bits("bUseOverride alone", written(override_only), with_last_byte(2));
    }

    // ---- the fee: retail's cost function against retail's charges ---------
    {
        const auto tax = [](uint32_t bits) {
            return RuntimeTaxDetails{CraftingCodec::kTaxDefaultValue, 0, std::bit_cast<float>(bits), 0.0f, true, true};
        };
        const auto retail = tax(0x3dccccccu), rounded_up = tax(0x3dcccccdu), half = tax(0x3f000000u);
        // 138 Granite crushed at Processing_T1's 5 a unit: 690 (7z granite).
        assert(138 * CraftingCodec::unit_fee(5, retail) == 690);
        // 5 a unit at retail's bits, but 6 at 0.1f: the bits matter.
        assert(CraftingCodec::unit_fee(5, retail) == 5 && CraftingCodec::unit_fee(5, rounded_up) == 6);
        // The construction crate: 247 at retail's bits (lumber pkt990), 248
        // at 0.1f, 338 at a 0.5 tax (the three Metalworking crates).
        assert(CraftingCodec::unit_fee(225, retail) == 247 && CraftingCodec::unit_fee(225, rounded_up) == 248);
        assert(CraftingCodec::unit_fee(225, half) == 338);
        // Braidwood timber x4 at 3265: 14364.
        assert(4 * CraftingCodec::unit_fee(3265, retail) == 14364);
        // The starter crate: 110. Coarse Thread's 23: 25.
        assert(CraftingCodec::unit_fee(100, retail) == 110 && CraftingCodec::unit_fee(23, retail) == 25);
        // The owning node's share never lowers the fee.
        auto owned = retail;
        owned.owning_node_tax_percent = 1.0f;
        assert(CraftingCodec::unit_fee(23, owned) == 25 && CraftingCodec::unit_fee(225, owned) == 247);
        // A flat rate is added before rounding; a negative total levies nothing.
        auto flat = retail;
        flat.flat_rate = 3;
        assert(CraftingCodec::unit_fee(100, flat) == 113);
        flat.flat_rate = -50;
        assert(CraftingCodec::unit_fee(100, flat) == 100);

        // Every charge whose station TaxPercent was captured
        // (verify-wire/fixtures/fee_charges.json, 37): the rule charges no
        // less than retail did -- some characters paid a lower rate of their
        // own, none a higher -- and exactly what 17 of them paid, among them
        // every one above.
        std::ifstream in(std::string(AOC_REPO_ROOT) + "/tools/re/crafting/verify-wire/fixtures/fee_charges.json");
        assert(in && "fee_charges.json missing");
        const auto charges = nlohmann::json::parse(in);
        int captured = 0, exact = 0;
        for (const auto& charge : charges) {
            if (charge.at("tax").is_null() || charge.at("u").is_null()) continue;
            const auto units = charge.at("Q").get<uint64_t>();
            const auto unit = static_cast<uint64_t>(charge.at("u").get<double>());
            const auto paid = charge.at("fee").get<uint64_t>();
            RuntimeTaxDetails at = retail;
            at.tax_percent = static_cast<float>(charge.at("tax").get<double>());
            at.owning_node_tax_percent = static_cast<float>(charge.at("own").get<double>());
            const auto charged = units * CraftingCodec::unit_fee(unit, at);
            if (charged < paid) {
                std::fprintf(stderr, "[FAIL] %s: the rule charges %llu, retail %llu\n",
                             charge.at("recipe").get<std::string>().c_str(), static_cast<unsigned long long>(charged),
                             static_cast<unsigned long long>(paid));
                assert(false);
            }
            ++captured;
            exact += charged == paid;
        }
        assert(captured == 37 && exact == 17);
    }

    // ---- 943: what the player crafts with ----------------------------------
    {
        // Kal Torhum's Market crate: a Common certificate, then Granite,
        // Snowdrop and Frostflash for the three tags (Anvils).
        const auto coa = read_943("craft_943_start_craft_coa_pkt948.bits");
        assert(coa.station && coa.station->ObjectId == 30834);
        assert(coa.transaction && CraftingCodec::transaction_hex(*coa.transaction) == "5980e8bb4a5dc50cab3f56b66ebbafcb");
        assert(coa.recipe == 0x5429e877e5da005cULL && coa.sub_recipe == 0 && coa.quantity == 1);
        assert(coa.general.size() == 1 && coa.general[0].item == 0x5429e877bf930013ULL);
        assert((coa.general[0].costs == std::vector<CraftCost>{{0, 1, false}}));
        assert(coa.flexible.empty() && coa.tags.size() == 3);
        assert((coa.tags[0].tags == std::vector<std::string>{"harvesting.type.ore", "Anvils"}));
        assert(coa.tags[0].resources.size() == 1 && coa.tags[0].resources[0].item == 0x5429e42c5199001fULL);
        assert((coa.tags[0].resources[0].costs == std::vector<CraftCost>{{0, 12, false}}));
        assert(coa.tags[1].tags[0] == "harvesting.type.plants" && coa.tags[1].resources[0].costs[0].count == 12);
        assert(coa.tags[2].tags[0] == "harvesting.type.animals" && coa.tags[2].resources[0].costs[0].count == 5);
        assert(!coa.auto_select && !coa.use_exact);

        // Joeva's, with an Uncommon certificate and several items to a tag
        // (Riverlands: Zinc 3, Basalt 5, Tin 4; Eastern Hemlock 2, Oak 10;
        // Largemouth Bass 5) -- the shape a starter crate's 943 has.
        const auto tank = read_943("craft_943_start_craft_tank170313_pkt339.bits");
        assert(CraftingCodec::transaction_hex(*tank.transaction) == "168ae65a455c22856cf302ab63b602fb");
        assert(tank.general.size() == 1 && tank.general[0].costs[0].rarity == 1);
        assert(tank.tags.size() == 3 && tank.tags[0].resources.size() == 3 && tank.tags[1].resources.size() == 2);
        assert(tank.tags[0].tags[1] == "Riverlands");
        int ore = 0;
        for (const auto& resource : tank.tags[0].resources) ore += resource.costs[0].count;
        assert(ore == 12);

        // The construction crate's: no general resources, one tag of two items.
        const auto lumber = read_943("craft_943_start_craft_lumber_pkt714.bits");
        assert(lumber.general.empty() && lumber.tags.size() == 1 && lumber.tags[0].resources.size() == 2);
        assert((lumber.tags[0].tags == std::vector<std::string>{"Item.Resource.Raw.Wood"}));
        assert(CraftingCodec::transaction_hex(*lumber.transaction) == "1b55045a408518c1a30371a6f4691e59");

        // Cut short anywhere, it is refused, not misread.
        const auto bits = read_bit_text("craft_943_start_craft_tank170313_pkt339.bits");
        for (const size_t cut : {size_t{1}, size_t{200}, size_t{400}, bits.count - 1})
            assert(!CraftingCodec::read_start_craft(bits.bytes.data(), bits.bytes.size(), 0, cut));
    }

    // ---- 78: F on the station ---------------------------------------------
    {
        const auto press = read_bit_text("craft_78_station_interact_coa_pkt49.bits");
        const auto request = HomeAttunementCodec::read_interact(press.bytes.data(), press.bytes.size(), 0, press.count);
        assert(request && request->interactable.ObjectId == 30834 + 2 && request->interactable.ServerId == 11);
        assert(request->counter == 31 && !request->zone_id);
    }

    std::cout << "Crafting codec: the 192s, 943s and the station's 78 match retail bit for bit; 174 and 696 the "
                 "exe's shape; the fee rule charges retail's 37 captured fees or more, 17 exactly\n";
    return 0;
}
