// A processing job on the wire (protocol/emit/craft_state_codec.h,
// docs/crafting.md C3), held bit for bit against every retail one the
// research cut out of the captures (design generator and
// verify-recipes/fixtures):
//
//   * FCraftItemState in 299 ClientUpdateCraftingStationUI: a job queued
//     InProgress (copper ingot pkt509) and Pending (bagkindo pkt515, granite
//     x138 pkt910), pushed Complete with its XpRolls and ItemRolls and the
//     next promoted (resonite pkt262), Claimed (copper ingot pkt148), and the
//     T1 Coarse Thread job at a Weaving station (bard pkt237, pkt130) --
//     read, checked against the research's decode, written back to the
//     last bit;
//   * 842 ServerSendProcessingStationRequest, Claimed with the Complete state
//     echoed (copper ingot pkt145, red ink x250 pkt514, the warehouse claim
//     pkt689, Coarse Thread pkt124, basalt and copper fragments) and the
//     client's Cancelled (synthetic, from the exe);
//   * 192 ClientOpenCraftingStationUI with the player's jobs (claim pkt64
//     Complete, 4069 bits; bagkindo pkt67; resonite pkt91; saelacith pkt64's
//     three) and with none (pkt54, 293 bits);
//   * 240 ClientRecieveBatchedStorageEvents: a claim's Adds, one to 13 a
//     batch (copper ingot pkt149/150, red ink pkt518, pkt695/698, a crit at
//     quality 16);
//   * the three RPC indices against the client's own function table.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/rpc/net_function_table.h"
#include "protocol/emit/craft_state_codec.h"
#include "protocol/emit/crafting_codec.h"
#include "protocol/emit/item_storage_event_codec.h"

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
using Json = nlohmann::json;

namespace {

struct Bits {
    std::vector<uint8_t> bytes;
    size_t count = 0;
};

/// A fixture of the crafting research, by its path under design generator.
Bits read_crafting(const std::string& path) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/tools/re/crafting/" + path);
    if (!in) std::fprintf(stderr, "[FAIL] fixture missing: %s\n", path.c_str());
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

Json read_json(const std::string& path) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/tools/re/crafting/" + path);
    assert(in && "fixture json missing");
    return Json::parse(in);
}

void same_bits(const std::string& what, const BunchWriter& written, const Bits& retail) {
    if (written.bit_pos() != retail.count) {
        std::fprintf(stderr, "[FAIL] %s: %zu bits written, %zu captured\n", what.c_str(), written.bit_pos(),
                     retail.count);
        assert(false);
    }
    for (size_t i = 0; i < retail.count; ++i)
        if (((written.data()[i >> 3] >> (i & 7)) & 1) != ((retail.bytes[i >> 3] >> (i & 7)) & 1)) {
            std::fprintf(stderr, "[FAIL] %s: bit %zu differs\n", what.c_str(), i);
            assert(false);
        }
}

uint64_t hex_of(const Json& value) {
    if (value.is_number()) return value.get<uint64_t>();
    return std::stoull(value.get<std::string>(), nullptr, 16);
}

/// "87b5f1d8-488387db-60b4c4ae-65f5158d" as the codec's 32 hex digits.
std::string dashless(const std::string& text) {
    std::string out;
    for (const char c : text)
        if (c != '-') out.push_back(c);
    return out;
}

/// A state against the wire lane's decode of it (design generator
/// `state`): every scalar, every selection, every roll.
void matches_decode(const std::string& what, const StationCraftItemState& state, const Json& decoded) {
    const auto fail = [&](const char* field) {
        std::fprintf(stderr, "[FAIL] %s: %s differs from the research's decode\n", what.c_str(), field);
        assert(false);
    };
    if (state.recipe != hex_of(decoded["RecipeId"])) fail("RecipeId");
    if (state.sub_recipe != hex_of(decoded["SubRecipeId"])) fail("SubRecipeId");
    if (std::bit_cast<uint64_t>(state.start_time) != hex_of(decoded["StartTime"])) fail("StartTime");
    if (std::bit_cast<uint32_t>(state.duration) != decoded["Duration"].get<uint32_t>()) fail("Duration");
    if (state.quantity != decoded["Quantity"].get<int32_t>()) fail("Quantity");
    const auto selections = [&](const std::vector<StationCraftResourceSelection>& list, const Json& rows) {
        if (list.size() != rows.size()) return false;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].item != hex_of(rows[i]["record"]) || list[i].costs.size() != rows[i]["counts"].size())
                return false;
            for (size_t c = 0; c < list[i].costs.size(); ++c) {
                const auto& row = rows[i]["counts"][c];
                if (list[i].costs[c] != CraftCost{row[0].get<uint8_t>(), row[1].get<int32_t>(), row[2].get<int>() != 0})
                    return false;
            }
        }
        return true;
    };
    if (!selections(state.general, decoded["General"])) fail("General");
    if (!selections(state.flexible, decoded["Flexible"])) fail("Flexible");
    if (state.tags.size() != decoded["Tag"].size()) fail("Tag");
    if (CraftStateCodec::guid_hex(state.transaction) != dashless(decoded["ClientTransactionId"])) fail("txn");
    if (CraftStateCodec::guid_hex(state.craft_id) != dashless(decoded["CraftId"])) fail("CraftId");
    if (state.status != decoded["Status"].get<uint8_t>()) fail("Status");
    if (!state.fuel.empty() || !decoded["FuelItems"].empty()) fail("FuelItems");
    if (state.uses_exact_items != decoded["bUsesExactItems"].get<uint32_t>()) fail("bUsesExactItems");
    if (state.pad_b5 != decoded["PadB5"].get<uint8_t>()) fail("PadB5");
    if (!state.complete()) {
        if (!state.xp_rolls.empty() || !state.item_rolls.empty()) fail("rolls without Complete");
        return;
    }
    if (state.xp_rolls.size() != decoded["XpRolls"].size()) fail("XpRolls");
    for (size_t i = 0; i < state.xp_rolls.size(); ++i) {
        const auto& row = decoded["XpRolls"][i];
        if (state.xp_rolls[i] != StationCraftXpRoll{hex_of(row[0]), hex_of(row[1]), row[2].get<int64_t>()}) fail("XpRoll");
    }
    if (state.item_rolls.size() != decoded["ItemRolls"].size()) fail("ItemRolls");
    for (size_t i = 0; i < state.item_rolls.size(); ++i) {
        const auto& row = decoded["ItemRolls"][i];
        const auto& item = state.item_rolls[i];
        if (item.instance.variant.item_id != hex_of(row["record"]) || item.quantity != row["qty"].get<uint32_t>() ||
            item.quality != row["quality"].get<uint32_t>() || item.creation_time != hex_of(row["created"]) ||
            item.instance.id != dashless(row["guid"]))
            fail("ItemRoll");
    }
    if (state.node_xp != decoded["NodeXp"].get<int32_t>() || state.guild_xp != decoded["GuildXp"].get<int32_t>() ||
        state.player_level_at_queue != decoded["PlayerLevelAtQueue"].get<int32_t>())
        fail("NodeXp/GuildXp/PlayerLevelAtQueue");
}

/// A 299 read, its states checked against `decoded` when given, and written
/// back bit for bit.
CraftStateCodec::UpdateStationUi round_trip_299(const std::string& path, const Json* decoded = nullptr) {
    const auto bits = read_crafting(path + ".bits");
    const auto read = CraftStateCodec::read_update_station_ui(bits.bytes.data(), bits.bytes.size(), 0, bits.count);
    if (!read) std::fprintf(stderr, "[FAIL] 299 %s does not read\n", path.c_str());
    assert(read && read->station);
    if (decoded) {
        assert(read->states.size() == (*decoded)["states"].size());
        for (size_t i = 0; i < read->states.size(); ++i)
            matches_decode(path, read->states[i], (*decoded)["states"][i]);
    }
    same_bits("299 " + path, CraftStateCodec::update_station_ui_parameters(*read->station, read->states), bits);
    // One bit short, or one over, is refused.
    assert(!CraftStateCodec::read_update_station_ui(bits.bytes.data(), bits.bytes.size(), 0, bits.count - 1));
    return *read;
}

ProcessingStationRequest round_trip_842(const std::string& path) {
    const auto bits = read_crafting(path + ".bits");
    const auto read = CraftStateCodec::read_processing_request(bits.bytes.data(), bits.bytes.size(), 0, bits.count);
    if (!read) std::fprintf(stderr, "[FAIL] 842 %s does not read\n", path.c_str());
    assert(read && read->station && read->state && read->request);
    same_bits("842 " + path, CraftStateCodec::processing_request_parameters(*read), bits);
    assert(!CraftStateCodec::read_processing_request(bits.bytes.data(), bits.bytes.size(), 0, bits.count - 1));
    return *read;
}

OpenStationUi round_trip_192(const std::string& path) {
    const auto bits = read_crafting(path + ".bits");
    const auto read = CraftingCodec::read_open_station_ui(bits.bytes.data(), bits.bytes.size(), 0, bits.count);
    if (!read) std::fprintf(stderr, "[FAIL] 192 %s does not read\n", path.c_str());
    assert(read);
    same_bits("192 " + path, CraftingCodec::open_station_ui_parameters(read->station, read->tax, read->states), bits);
    return *read;
}

std::vector<ItemStorageEventWire> round_trip_240(const std::string& path) {
    const auto bits = read_crafting(path + ".bits");
    size_t pos = 0;
    const auto events = ItemStorageEventCodec::decode_batch(bits.bytes.data(), bits.count, pos);
    if (pos != bits.count) std::fprintf(stderr, "[FAIL] 240 %s: read to bit %zu of %zu\n", path.c_str(), pos, bits.count);
    assert(pos == bits.count);
    same_bits("240 " + path, ItemStorageEventCodec::encode_batch(events), bits);
    return events;
}

}  // namespace

int main() {
    using aoc::net::rpc::NetFunctionTable;
    // The indices, against the client's own function table.
    {
        using Cache = NetFunctionTable::Cache;
        assert(NetFunctionTable::index_of("ClientUpdateCraftingStationUI", Cache::Controller) ==
               CraftStateCodec::kClientUpdateCraftingStationUI);
        assert(NetFunctionTable::index_of("ServerSendProcessingStationRequest", Cache::Controller) ==
               CraftStateCodec::kServerSendProcessingStationRequest);
        assert(NetFunctionTable::index_of("ClientRecieveBatchedStorageEvents", Cache::Controller) ==
               ItemStorageEventCodec::kClientReceiveBatchedStorageEvents);
    }

    // 299: every captured one, against the wire lane's decode.
    for (const auto* name : {"proc_299_inprogress_copper_ingot_pkt509", "proc_299_pending_bagkindo_pkt515",
                             "proc_299_pending_qty138_granite_pkt910", "claim_299_push_complete_resonite_pkt262",
                             "claim_299_push_next_inprogress_resonite_pkt262", "claim_299_claimed_copper_ingot_pkt148"}) {
        const std::string path = std::string("wire/fixtures/") + name;
        const auto json = read_json(path + ".json");
        round_trip_299(path, &json["decoded"]);
    }
    {
        // The granite job: 138 units, 60 s each, Pending behind another; the
        // 943's two stacks of 69 echoed.
        const auto granite = round_trip_299("wire/fixtures/proc_299_pending_qty138_granite_pkt910");
        const auto& state = granite.states.at(0);
        assert(state.quantity == 138 && state.duration == 8280.0f);
        assert(state.status == static_cast<uint8_t>(ProcessingJobStatus::Pending));
        assert((state.general.at(0).costs == std::vector<CraftCost>{{0, 69, false}, {0, 69, false}}));
        // The Complete push: two XpRolls, one ItemRoll, PlayerLevelAtQueue 20.
        const auto done = round_trip_299("wire/fixtures/claim_299_push_complete_resonite_pkt262");
        const auto& complete = done.states.at(0);
        assert(complete.complete() && complete.xp_rolls.size() == 2 && complete.item_rolls.size() == 1);
        assert(complete.xp_rolls[0].xp_type == CraftStateCodec::kProfessionXpType);
        assert(complete.xp_rolls[1].xp_guid == CraftStateCodec::kAdventuringXpGuid &&
               complete.xp_rolls[1].xp_type == CraftStateCodec::kAdventuringXpType);
        assert(complete.player_level_at_queue == 20);
    }
    // The research's other 299s, T1 among them.
    for (const auto* name : {"craft_299_7z_world_processing__red_ink_claim_pkt517",
                             "craft_299_7z_world_processing__red_ink_claim_pkt694",
                             "craft_299_7z_world_processing__start_sanding_commo_pkt910",
                             "craft_299_Basalt__basalt_sand_claim_pkt160", "craft_299_Basalt__basalt_sand_processing_pkt404",
                             "craft_299_Copper__copper_fragment_claim_pkt279",
                             "craft_299_Copper__copper_fragment_craft_pkt330"})
        round_trip_299(std::string("verify-recipes/fixtures/") + name);
    {
        // Weaving_T1_Thread_Coarse at a T1 Weaving station (bard pkt237):
        // queued InProgress, 30 s, the plant under its tag cost, the 943's
        // transaction; claimed at pkt130 with the same shape, Status 4.
        const auto queued =
            round_trip_299("verify-recipes/fixtures/craft_299_Coarse_Thread__bard_processing_weaving_c_pkt237");
        const auto& job = queued.states.at(0);
        assert(job.recipe == 0x5429e9331ac50160ULL && job.quantity == 1 && job.duration == 30.0f);
        assert(job.start_time == 15012043.0);  // whole seconds: StartTime is rounded up (verify-wire/v3_clock.txt)
        assert(job.status == static_cast<uint8_t>(ProcessingJobStatus::InProgress));
        assert(job.general.empty() && job.flexible.empty() && job.tags.size() == 1);
        assert((job.tags[0].tags == std::vector<std::string>{"Item.Resource.Raw.Plant"}));
        assert(job.tags[0].resources.at(0).item == 0x5429e41c88870000ULL);  // Daffodil
        assert(CraftStateCodec::guid_hex(job.transaction) == "a906053d4908a9133be47b9b8e0bf653");
        assert(CraftStateCodec::guid_hex(job.craft_id) == "e455d93285794ffc997a43246f747e6b");
        assert(job.uses_exact_items == 1 && job.pad_b5 == 0);
        const auto claimed =
            round_trip_299("verify-recipes/fixtures/craft_299_Coarse_Thread__bard_processingclaim_weav_pkt130");
        assert(claimed.states.at(0).status == static_cast<uint8_t>(ProcessingJobStatus::Claimed));
        assert(claimed.states.at(0).craft_id == job.craft_id && claimed.states.at(0).item_rolls.empty());
    }

    // 842: Claimed, the Complete state echoed with its rolls.
    for (const auto* name : {"claim_842_claimed_copper_ingot_pkt145", "claim_842_claimed_qty250_redink_pkt514",
                             "claim_842_claimed_warehouse_redink_pkt689"}) {
        const std::string path = std::string("wire/fixtures/") + name;
        const auto json = read_json(path + ".json");
        const auto request = round_trip_842(path);
        matches_decode(path, *request.state, json["decoded"]["state"]);
        assert(*request.request == json["decoded"]["request"].get<uint8_t>());
        assert(request.warehouse == (json["decoded"]["bWarehouse"].get<int>() != 0));
    }
    {
        const auto ingot = round_trip_842("wire/fixtures/claim_842_claimed_copper_ingot_pkt145");
        assert(*ingot.request == static_cast<uint8_t>(ProcessingJobStatus::Claimed) && !ingot.warehouse);
        assert(ingot.state->item_rolls.size() == 2);  // the ingot and its slag
        const auto ink = round_trip_842("wire/fixtures/claim_842_claimed_qty250_redink_pkt514");
        assert(ink.state->quantity == 250 && ink.state->item_rolls.size() == 1 &&
               ink.state->item_rolls[0].quantity == 250);
        assert(ink.state->xp_rolls.at(0).amount == 12500 && ink.state->xp_rolls.at(1).amount == 30000);
        const auto warehouse = round_trip_842("wire/fixtures/claim_842_claimed_warehouse_redink_pkt689");
        assert(warehouse.warehouse);
        // The T1 Coarse Thread claim: Weaving 50, Adventuring 115 (level 22),
        // one ItemRoll -- the research decoded it only to bit 1682.
        const auto thread =
            round_trip_842("verify-recipes/fixtures/claim_842_Coarse_Thread__bard_processingclaim_weav_pkt124");
        assert(thread.state->recipe == 0x5429e9331ac50160ULL && thread.state->complete());
        assert((thread.state->xp_rolls ==
                std::vector<StationCraftXpRoll>{{0x62e8f9715682ULL, CraftStateCodec::kProfessionXpType, 50},
                                         {CraftStateCodec::kAdventuringXpGuid, CraftStateCodec::kAdventuringXpType, 115}}));
        assert(thread.state->item_rolls.size() == 1 &&
               thread.state->item_rolls[0].instance.variant.item_id == 0x5429e9331a2c015fULL &&  // Coarse Thread
               thread.state->item_rolls[0].quantity == 1 && thread.state->item_rolls[0].quality == 1);
        assert(*thread.request == static_cast<uint8_t>(ProcessingJobStatus::Claimed) && !thread.warehouse);
        round_trip_842("verify-recipes/fixtures/claim_842_Basalt__basalt_sand_claim_pkt156");
        round_trip_842("verify-recipes/fixtures/claim_842_Copper__copper_fragment_claim_pkt274");
        // Cancelled, as the client's HandleCancelAccepted sends it (from the
        // exe: RequestType 5, bWarehouse 0).
        // A valid layout the codec must still read; the real client can only send a Pending or InProgress state with a
        // cancel (a row shows Cancel until a Complete 299 turns it to Claim, SetData protocol-ref).
        const auto cancel = round_trip_842("wire/fixtures/synthetic_842_cancelled");
        assert(*cancel.request == static_cast<uint8_t>(ProcessingJobStatus::Cancelled) && !cancel.warehouse);
        // No state, no request type: still read, each behind its bit.
        ProcessingStationRequest bare;
        bare.station = ingot.station;
        const auto written = CraftStateCodec::processing_request_parameters(bare);
        assert(written.bit_pos() == 1 + 128 + 1 + 1 + 1);
        const auto back = CraftStateCodec::read_processing_request(written.data(), (written.bit_pos() + 7) / 8, 0,
                                                                   written.bit_pos());
        assert(back && back->station && !back->state && !back->request && !back->warehouse);
    }

    // The cancel, pinned to the copper ingot job's captured bytes (pkt509 queued it InProgress, pkt148 claimed it: the
    // same transaction and CraftId). Retail's reply to a cancel was never captured; the client empties the row on a 299
    // whose state carries its ClientTransactionId with Status 5 (HandleCraftStatesUpdated protocol-ref). The Status byte
    // is bits 1090-1097 of the 299: Claimed (4) -> Cancelled (5) sets bit 1090 alone, InProgress (2) -> 5 bits 1090-1092.
    {
        const auto running_bits = read_crafting("wire/fixtures/proc_299_inprogress_copper_ingot_pkt509.bits");
        const auto claimed_bits = read_crafting("wire/fixtures/claim_299_claimed_copper_ingot_pkt148.bits");
        const auto running = round_trip_299("wire/fixtures/proc_299_inprogress_copper_ingot_pkt509");
        const auto claimed = round_trip_299("wire/fixtures/claim_299_claimed_copper_ingot_pkt148");
        assert(running_bits.count == 1170 && claimed_bits.count == 1170);
        assert(running.states.at(0).transaction == claimed.states.at(0).transaction &&
               running.states.at(0).craft_id == claimed.states.at(0).craft_id);
        auto cancelled = claimed.states.at(0);
        cancelled.status = static_cast<uint8_t>(ProcessingJobStatus::Cancelled);
        const auto wire = CraftStateCodec::update_station_ui_parameters(*claimed.station, {cancelled});
        assert(wire.bit_pos() == 1170);
        const auto bit = [](const uint8_t* data, size_t i) { return (data[i >> 3] >> (i & 7)) & 1; };
        std::vector<size_t> from_claimed, from_running;
        for (size_t i = 0; i < 1170; ++i) {
            if (bit(wire.data(), i) != bit(claimed_bits.bytes.data(), i)) from_claimed.push_back(i);
            if (bit(wire.data(), i) != bit(running_bits.bytes.data(), i)) from_running.push_back(i);
        }
        assert((from_claimed == std::vector<size_t>{1090}));
        assert((from_running == std::vector<size_t>{1090, 1091, 1092}));
        // The client's would-be 842 Cancel of that running job: pkt509's station and state, RequestType 5, bWarehouse 0
        // (the exe's HandleCancelAccepted): [1][station][1][the state][1][3 bits 5][0], 1170 - 146 + 135 = 1159 bits.
        ProcessingStationRequest asked;
        asked.station = running.station;
        asked.state = running.states.at(0);
        asked.request = static_cast<uint8_t>(ProcessingJobStatus::Cancelled);
        const auto request = CraftStateCodec::processing_request_parameters(asked);
        assert(request.bit_pos() == 1159);
        const std::vector<int> tail{1, 1, 0, 1, 0};  // present, RequestType 5 LSB first, bWarehouse 0
        for (size_t i = 0; i < tail.size(); ++i) assert(bit(request.data(), 1154 + i) == tail[i]);
        for (size_t i = 0; i < 1170 - 146; ++i) assert(bit(request.data(), 130 + i) == bit(running_bits.bytes.data(), 146 + i));
        const auto back = CraftStateCodec::read_processing_request(request.data(), (request.bit_pos() + 7) / 8, 0, request.bit_pos());
        assert(back && back->request && *back->request == static_cast<uint8_t>(ProcessingJobStatus::Cancelled) && !back->warehouse);
        assert(back->state && back->state->status == static_cast<uint8_t>(ProcessingJobStatus::InProgress) &&
               back->state->transaction == running.states.at(0).transaction);
    }

    // 192 with the player's jobs, and without.
    {
        const auto empty = round_trip_192("wire/fixtures/proc_192_open_empty_copper_ingot_pkt54");
        assert(empty.states.empty());
        assert(CraftingCodec::open_station_ui_parameters(empty.station, empty.tax).bit_pos() == 293);
        const auto complete = round_trip_192("wire/fixtures/claim_192_open_complete_copper_ingot_pkt64");
        assert(complete.states.size() == 1 && complete.states[0].complete());
        const auto two = round_trip_192("wire/fixtures/proc_192_open_inprogress_pending_bagkindo_pkt67");
        assert(two.states.size() == 2 && two.states[0].status == 2 && two.states[1].status == 1);
        const auto resonite = round_trip_192("wire/fixtures/claim_192_open_pending_inprogress_resonite_pkt91");
        assert(resonite.states.size() == 2);
        const auto three = round_trip_192("wire/fixtures/claim_192_open_three_states_saelacith_pkt64");
        assert(three.states.size() == 3);
        round_trip_192("wire/fixtures/fc_192_open_no_states_tankcraft_pkt111");
    }

    // 240: a claim's Adds, batched.
    {
        const auto slag = round_trip_240("wire/fixtures/claim_240_add_slag_copper_ingot_pkt149");
        const auto ingot = round_trip_240("wire/fixtures/claim_240_add_ingot_copper_ingot_pkt150");
        assert(slag.size() == 1 && ingot.size() == 1);
        assert(ingot[0].event_type == static_cast<uint8_t>(ItemStorageEventCodec::EventType::Add));
        assert(ingot[0].loot && ingot[0].loot->type == LootCalloutWire::kLoot && ingot[0].transaction_ids.empty());
        assert(ingot[0].item->instance.variant.item_id == 0x63484db656c2ULL && ingot[0].item->quality == 6);
        const auto stacks = round_trip_240("wire/fixtures/claim_240_add_13_stacks_redink_pkt518");
        assert(stacks.size() == 13);
        round_trip_240("wire/fixtures/claim_240_add_warehouse_redink_pkt695");
        round_trip_240("wire/fixtures/claim_240_add_crit_q16_tankproc_pkt274");
        assert(round_trip_240("xp/fixtures/rpc240_batched_storage_events_red_ink_pkt695").size() == 2);
        assert(round_trip_240("xp/fixtures/rpc240_batched_storage_events_red_ink_pkt698").size() == 1);
        // An empty batch is its presence bit alone.
        assert(ItemStorageEventCodec::encode_batch({}).bit_pos() == 1);
    }

    // A state written from nothing reads back as written.
    {
        StationCraftItemState state;
        state.recipe = 0x5429e9331ac50160ULL;
        state.start_time = 1790000000.0;
        state.duration = 150.0f;
        state.quantity = 5;
        state.tags.push_back({{StationCraftResourceSelection{0x5429e41c88870000ULL, {{0, 5, false}}}},
                              {"Item.Resource.Raw.Plant"}});
        state.transaction = {1, 2, 3, 4};
        state.craft_id = {5, 6, 7, 8};
        state.status = static_cast<uint8_t>(ProcessingJobStatus::Complete);
        state.xp_rolls = {{0x62e8f9715682ULL, CraftStateCodec::kProfessionXpType, 250}};
        PlainItemWireState roll;
        roll.instance.id = "0123456789abcdef0123456789abcdef";
        roll.instance.variant.item_id = 0x5429e9331a2c015fULL;
        roll.quantity = 5;
        roll.quality = 1;
        roll.creation_time = 0x8de68bc80850250ULL;
        state.item_rolls = {roll};
        state.player_level_at_queue = 7;
        BunchWriter out;
        CraftStateCodec::write_state(out, state);
        craft_wire::Reader in{out.data(), (out.bit_pos() + 7) / 8, 0, out.bit_pos()};
        const auto back = CraftStateCodec::read_state(in);
        assert(back && in.pos == out.bit_pos());
        assert(back->recipe == state.recipe && back->start_time == state.start_time && back->duration == 150.0f);
        assert(back->tags == state.tags && back->xp_rolls == state.xp_rolls && back->item_rolls.size() == 1);
        assert(back->item_rolls[0].instance.id == roll.instance.id && back->player_level_at_queue == 7);
        // The same state not Complete carries no rolls: 2 x 32 + 3 x 32 fewer
        // bits and the ItemRoll's.
        state.status = static_cast<uint8_t>(ProcessingJobStatus::InProgress);
        BunchWriter shorter;
        CraftStateCodec::write_state(shorter, state);
        assert(shorter.bit_pos() < out.bit_pos());
        craft_wire::Reader again{shorter.data(), (shorter.bit_pos() + 7) / 8, 0, shorter.bit_pos()};
        const auto running = CraftStateCodec::read_state(again);
        assert(running && running->xp_rolls.empty() && running->item_rolls.empty());
        // GUID text both ways.
        assert(CraftStateCodec::guid_words("0000000100000002000000030000000a") ==
               (std::array<uint32_t, 4>{1, 2, 3, 10}));
        assert(!CraftStateCodec::guid_words("xyz"));
    }

    std::cout << "test_craft_state_codec: ok\n";
}
