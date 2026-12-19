// A player's quests and a commission board on the wire (protocol/emit/
// cityhash64.h, quest_codec.h, commission_board_codec.h, callout_codec.h;
// docs/crafting.md C5b-d), bit for bit against retail in
// design generator and verify-boards/fixtures:
//
//   * CityHash64 against the 22 variable keys of rottenrogues pkt202 (an
//     accepted commission) and requisition pkt249 (a progress, Count 7);
//   * QuestConsumerComponent field 2 -- the accepted commission of pkt202,
//     three world-entry caches (joeva pkt2180, unstuck pkt3152 with its raw
//     vectors, the Emberspring revive's pkt476 with Bonfire's two
//     commissions) -- read to the last bit and written back; field 4 of
//     pkt202 and pkt249 built from the quest's state, and joeva pkt2180's
//     DutyPatrol (26 variables, the quest's local last); the deletes of pkt575;
//     pkt202's and pkt575's whole blocks' fields; the verifier's derived
//     Aven's End bandits items;
//   * field 3, the map markers: pkt202's built from its objective's design
//     override (quantized), the Emberspring revive's three Bonfire items and
//     its two Gather ones, which hold no cluster (pkt476), built from their
//     values, unstuck pkt3152's and joeva
//     pkt2180's read and written back, the research's derived Aven's End
//     bandits accept and delete;
//   * field 5, QuestGiverInfos: an item's leaves in the client's own order,
//     written out by hand, read back; a marker taken down; the block's field
//     header; the Emberspring revive's world entry (pkt476, twelve givers)
//     and its one more (pkt1105) read to the last bit and written back;
//   * the quest toasts (started pkt202, completed pkt575, abandoned pkt152)
//     and the node-XP line (pkt532) through CalloutCodec;
//   * 718, 719 and 374 read; 190 empty; 191 and 994 against the lane's
//     derived fixtures; handle 56 against the verifier's derived list;
//   * the seven RPC indices against the client's function table.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/rpc/net_function_table.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/cityhash64.h"
#include "protocol/emit/commission_board_codec.h"
#include "protocol/emit/quest_codec.h"
#include "tests/source_pins.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

using namespace aoc::protocol::emit;

namespace {

std::string read_bits(const std::string& path) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/tools/re/crafting/" + path + ".bits");
    assert(in && "fixture missing");
    std::string out;
    char c;
    while (in.get(c))
        if (c == '0' || c == '1') out.push_back(c);
    return out;
}

nlohmann::json read_meta(const std::string& path) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/tools/re/crafting/" + path + ".meta.json");
    assert(in && "fixture meta missing");
    return nlohmann::json::parse(in);
}

std::vector<uint8_t> bytes_of(const std::string& bits) {
    std::vector<uint8_t> out((bits.size() + 7) / 8 + 8, 0);
    for (size_t i = 0; i < bits.size(); ++i)
        if (bits[i] == '1') out[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
    return out;
}

std::string bits_of(const BunchWriter& writer) {
    std::string out;
    for (size_t i = 0; i < writer.bit_pos(); ++i) out.push_back(((writer.data()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return out;
}

void same(const char* what, const std::string& built, const std::string& retail) {
    if (built == retail) return;
    size_t at = 0;
    while (at < built.size() && at < retail.size() && built[at] == retail[at]) ++at;
    std::fprintf(stderr, "[FAIL] %s: differs at bit %zu (built %zu bits, retail %zu)\n", what, at, built.size(),
                 retail.size());
    assert(false);
}

QuestGuid guid_of(const nlohmann::json& words) {
    QuestGuid out{};
    for (size_t i = 0; i < 4; ++i) {
        const auto& w = words.at(i);
        out[i] = w.is_string() ? static_cast<uint32_t>(std::stoul(w.get<std::string>(), nullptr, 16))
                               : w.get<uint32_t>();
    }
    return out;
}

/// A field-2 fixture read and written back.
QuestFastArray<QuestInstanceWire> round_trip_cache(const char* what, const std::string& path) {
    const auto bits = read_bits(path);
    const auto bytes = bytes_of(bits);
    const auto cache = QuestCodec::read_quest_cache(bytes.data(), bits.size());
    if (!cache) std::fprintf(stderr, "[FAIL] %s: not read\n", what);
    assert(cache);
    same(what, bits_of(QuestCodec::quest_cache(*cache)), bits);
    return *cache;
}

/// A field-3 fixture read and written back.
QuestFastArray<QuestObjectiveMarkerWire> round_trip_markers(const char* what, const std::string& path) {
    const auto bits = read_bits(path);
    const auto bytes = bytes_of(bits);
    const auto cache = QuestCodec::read_marker_cache(bytes.data(), bits.size());
    if (!cache) std::fprintf(stderr, "[FAIL] %s: not read\n", what);
    assert(cache);
    same(what, bits_of(QuestCodec::marker_cache(*cache)), bits);
    return *cache;
}

/// "fe8c2b8e-18de4024-ba1eaadc-0fb3163b", the research's FGuid text: its
/// four words in wire order.
QuestGuid guid_text(const std::string& text) {
    QuestGuid out{};
    assert(text.size() == 35);
    for (size_t i = 0; i < 4; ++i) out[i] = static_cast<uint32_t>(std::stoul(text.substr(i * 9, 8), nullptr, 16));
    return out;
}

/// A research meta's field-3 item: its markers built from their centers
/// (quantized here, the header checked against the meta's) and radius bits.
QuestObjectiveMarkerWire marker_item_of(const nlohmann::json& item) {
    QuestObjectiveMarkerWire out;
    out.context = guid_text(item.at("context").get<std::string>());
    out.objective = std::stoull(item.at("objective").get<std::string>(), nullptr, 16);
    out.requester = guid_text(item.at("requester").get<std::string>());
    for (const auto& at : item.at("locations")) {
        QuestMarkerCluster marker;
        marker.display = at.at("display").get<uint8_t>();
        const auto& c = at.at("center");
        marker.center = QuestCodec::quantize(c.at(0).get<double>(), c.at(1).get<double>(), c.at(2).get<double>());
        assert(marker.center.header == at.at("header").get<int>());
        const auto word = static_cast<uint32_t>(std::stoul(at.at("radius_bits").get<std::string>(), nullptr, 16));
        std::memcpy(&marker.radius, &word, 4);
        assert(marker.radius == at.at("radius").get<float>());
        marker.completes_goto = at.at("completes_goto").get<int>() != 0;
        marker.location_id = at.at("location_id").get<uint64_t>();
        marker.override_set = at.at("override_set").get<int>() != 0;
        out.locations.push_back(marker);
    }
    return out;
}

}  // namespace

int main() {
    using aoc::net::rpc::NetFunctionTable;
    // ---- the indices, against the client's own function table -------------
    {
        using Cache = NetFunctionTable::Cache;
        assert(NetFunctionTable::index_of("ClientOpenCommissionBoardDialog", Cache::Controller) ==
               CommissionBoardCodec::kClientOpenCommissionBoardDialog);
        assert(NetFunctionTable::index_of("ClientOpenCommissionTurnInWindow", Cache::Controller) ==
               CommissionBoardCodec::kClientOpenCommissionTurnInWindow);
        assert(NetFunctionTable::index_of("ClientTurnInCommissionItemsRejection", Cache::Controller) ==
               CommissionBoardCodec::kClientTurnInCommissionItemsRejection);
        assert(NetFunctionTable::index_of("ServerAbandonQuests", Cache::Controller) ==
               CommissionBoardCodec::kServerAbandonQuests);
        assert(NetFunctionTable::index_of("ServerNCSBoardAcceptCommission", Cache::Controller) ==
               CommissionBoardCodec::kServerNCSBoardAcceptCommission);
        assert(NetFunctionTable::index_of("ServerNCSCompleteCommission", Cache::Controller) ==
               CommissionBoardCodec::kServerNCSCompleteCommission);
        assert(NetFunctionTable::index_of("ServerTurnInItems", Cache::Controller) ==
               CommissionBoardCodec::kServerTurnInItems);
    }

    // ---- CityHash64: the keys of an accept and a progress -----------------
    const auto accept4_meta = read_meta("boards/fixtures/questcomp_field4_accept_rottenrogues_pkt202");
    const uint64_t rotten_quest = 0x5429e8cf356f1c9fULL, rotten_objective = 0x5429e8cf356f1ca0ULL;
    {
        const auto& item = accept4_meta.at("decoded").at("changed").at(0).at(1);
        const auto key = guid_of(item.at("key"));
        const auto built = QuestCodec::variables(rotten_quest, rotten_objective, {}, {}, key);
        assert(built.vars.size() == 11);
        for (size_t i = 0; i < 11; ++i) {
            assert(built.vars[i].first == item.at("vars").at(i).at(0).get<uint64_t>());
            assert(built.vars[i].second == item.at("vars").at(i).at(1).get<int32_t>());
        }
    }
    const uint64_t buy_quest = 6064634477871104029ULL, buy_objective = 6064634477872021534ULL;
    {
        // requisition pkt249: the eleven, Count 7, rebuilt whole.
        const auto bits = read_bits("verify-boards/fixtures/rqv_progress_requisition_joeva_pkt249");
        const auto meta = read_meta("verify-boards/fixtures/rqv_progress_requisition_joeva_pkt249");
        const auto& changed = meta.at("decoded").at("changed").at(0);
        QuestFastArray<QuestVariablesWire> array;
        array.array_key = 10;
        array.base_key = 9;
        ObjectiveFlags objective;
        objective.count = 7;
        array.changed.push_back({changed.at(0).get<uint32_t>(),
                                 QuestCodec::variables(buy_quest, buy_objective, {}, objective,
                                                       guid_of(changed.at(1)))});
        same("pkt249 progress", bits_of(QuestCodec::variables_array(array)), bits);
        const auto bytes = bytes_of(bits);
        const auto read = QuestCodec::read_variables_array(bytes.data(), bits.size());
        assert(read && read->changed.size() == 1 && read->changed[0].second == array.changed[0].second);
    }
    // The empty string and the long paths of the hash, against the Python
    // port (verify-boards/cityhash.py).
    assert(cityhash64("") == 0x9ae16a3b2f90404fULL);

    // ---- field 2: an accept, read and written back -------------------------
    const auto accept2 = round_trip_cache("pkt202 field 2", "boards/fixtures/questcomp_field2_accept_rottenrogues_pkt202");
    {
        assert(accept2.array_key == 63 && accept2.base_key == 62 && accept2.changed.size() == 1 &&
               accept2.changed[0].first == 31);
        const auto& q = accept2.changed[0].second;
        assert(q.record == rotten_quest && q.objectives.size() == 1 && q.objectives[0].record == rotten_objective);
        // QuestPreviewGuid is the 718's guid (pkt147).
        assert((q.preview == QuestGuid{0xb634d389u, 0x6a5f4a42u, 0x9875aac7u, 0x5883cdedu}));
        assert(q.locality == 1 && q.instigator_item_type == 0x244fc238c1d3a8b5ULL && q.node == 0x5429e82cbafb002bULL);
        assert(q.reward.items.size() == 3 && q.reward.node_xp == 270 && q.reward.experience.size() == 1 &&
               q.reward.experience[0].second == 3696 && q.reward.source_tables[0].type == 0x244c80ffdffaf093ULL);
        assert(q.objectives[0].location.header == 65 && q.marker.completes_goto && !q.objectives[0].reward_aggregated);
    }
    // ---- field 4 of the same accept, built from the quest's state ---------
    {
        const auto bits = read_bits("boards/fixtures/questcomp_field4_accept_rottenrogues_pkt202");
        const auto& item = accept4_meta.at("decoded").at("changed").at(0).at(1);
        QuestFastArray<QuestVariablesWire> array;
        array.array_key = 65;
        array.base_key = 62;
        array.changed.push_back({31, QuestCodec::variables(rotten_quest, rotten_objective, {}, {},
                                                           guid_of(item.at("key")))});
        same("pkt202 field 4", bits_of(QuestCodec::variables_array(array)), bits);
        // The key is the quest's InstanceGuid.
        assert(array.changed[0].second.key == accept2.changed[0].second.instance);
        // And the block's three fields, 2, 3, 4: field 3 built from the
        // objective's design override (t366 zLegacy_COM_ANV_Cull_KalTorhum_
        // RotwaterBandits_Common_OBJ: one RadiusArea at (-1162808.445282,
        // -484640.763236, 16552.309842), 30000) against its own keys, ak 50
        // bk 49, ReplicationID 49; its requester is field 2's objective.
        const auto f2 = QuestCodec::quest_cache(accept2);
        QuestFastArray<QuestObjectiveMarkerWire> markers;
        markers.array_key = 50;
        markers.base_key = 49;
        QuestObjectiveMarkerWire rotten_marker;
        rotten_marker.objective = rotten_objective;
        rotten_marker.requester = accept2.changed[0].second.objectives[0].instance;
        QuestMarkerCluster circle;
        circle.display = 1;
        circle.center = QuestCodec::quantize(-1162808.445282, -484640.763236, 16552.309842);
        assert(circle.center.header == 86 &&
               (circle.center.components == std::array<uint64_t, 3>{3031496, 3709663, 16552}));
        circle.radius = 30000.0f;
        rotten_marker.locations.push_back(circle);
        markers.changed.push_back({49, rotten_marker});
        const auto f3 = QuestCodec::marker_cache(markers);
        same("pkt202 field 3", bits_of(f3), read_bits("boards/fixtures/questcomp_field3_accept_rottenrogues_pkt202"));
        const auto f4 = QuestCodec::variables_array(array);
        same("pkt202 block", bits_of(QuestCodec::fields({{2, &f2}, {3, &f3}, {4, &f4}})),
             read_bits("boards/fixtures/questcomp_block_accept_rottenrogues_pkt202"));
        const auto read = round_trip_markers("pkt202 field 3 read", "boards/fixtures/questcomp_field3_accept_rottenrogues_pkt202");
        assert(read.changed.size() == 1 && read.changed[0].second == rotten_marker);
    }
    // quantize: the zero vector is header 65 and three one-bit zeros; a
    // half rounds away from zero; -1 needs one bit, 1 two.
    {
        const auto zero = QuestCodec::quantize(0.4, -0.4, 0);
        assert(zero.header == 65 && (zero.components == std::array<uint64_t, 3>{0, 0, 0}));
        const auto half = QuestCodec::quantize(2.5, -2.5, -1);
        assert(half.header == 0x40 + 3 && (half.components == std::array<uint64_t, 3>{3, 5, 7}));
        assert(QuestCodec::quantize(-1, 0, 0).header == 65 && QuestCodec::quantize(1, 0, 0).header == 66);
    }

    // ---- three world entries' caches, read to the last bit ------------------
    const auto joeva2 =
        round_trip_cache("joeva pkt2180 field 2", "boards/fixtures/questcomp_field2_worldentry_joeva_pkt2180");
    // ---- field 4 of the same world entry: DutyPatrol's 26 variables, built by the one builder ----------------
    {
        // joeva's world-entry field 4 (pkt2180: array key 7, base key 0, 6 changed, 24 033 bits; docs/crafting.md:960-977)
        // holds the story SUB-quest DutyPatrol 0x5429e8dff63b00ff, which has no Custom, with 26 variables: the quest's four,
        // seven for each of its 3 objectives, and last NumObjectiveCompletions = 3, keyed by the CityHash64 of a PLAIN name
        // (0x332ca6586e62564d). That counter is the PARENT quest's SubQuest objective's (ALLTasks), which the three objectives
        // increment, and retail sends it in the item of the quest whose objectives increment it. 4 + 7N alone is 25. Every
        // objective is done: Completed 1, Active 0, Succeeded 1, Awake 1; Count 1, 3 and 1 (each one's own CompletionCount;
        // the fixture's own values, read with QuestCodec::read_variables_array).
        const std::string path = "boards/fixtures/questcomp_field4_worldentry_joeva_pkt2180";
        const auto bits = read_bits(path);
        const auto bytes = bytes_of(bits);
        auto cache = QuestCodec::read_variables_array(bytes.data(), bits.size());
        assert(cache && cache->changed.size() == 6 && cache->array_key == 7 && cache->base_key == 0);
        same("joeva pkt2180 field 4 round trip", bits_of(QuestCodec::variables_array(*cache)), bits);

        constexpr uint64_t kDutyPatrol = 0x5429e8dff63b00ffULL;
        constexpr uint64_t kLocalKey = 0x332ca6586e62564dULL;
        const QuestInstanceWire* quest = nullptr;
        for (const auto& [id, q] : joeva2.changed)
            if (q.record == kDutyPatrol) quest = &q;
        assert(quest && quest->objectives.size() == 3);
        QuestVariablesWire* held = nullptr;
        for (auto& [id, item] : cache->changed)
            if (item.key == quest->instance) held = &item;
        assert(held && held->vars.size() == 26 && held->vars.back() == std::make_pair(kLocalKey, int32_t{3}));

        QuestFlags quest_flags;  // Completed 1, Active 1, Failed 0, Paused 0
        quest_flags.completed = true;
        std::vector<QuestObjectiveVariables> objectives;
        const int32_t counts[3] = {1, 3, 1};
        for (size_t i = 0; i < 3; ++i) {
            QuestObjectiveVariables each;
            each.id = quest->objectives[i].record;
            each.flags.completed = each.flags.succeeded = true;
            each.flags.active = false;
            each.flags.count = counts[i];
            objectives.push_back(each);
        }
        QuestLocalVariable counter;
        counter.name =
            "zLegacy_CSQ_RVR_0130_WTL_WelcomeToTheLarder.zLegacy_CSQ_NOB_0130_WTL_Primary_ALLTasks.NumObjectiveCompletions";
        counter.value = 3;
        assert(cityhash64(counter.name) == kLocalKey);
        const auto built =
            QuestCodec::quest_variables(kDutyPatrol, quest_flags, objectives, std::vector<QuestLocalVariable>{counter},
                                        quest->instance);
        assert(built.vars.size() == 26);
        assert(built == *held);
        // Without the local the same quest is 25, which is not what retail sends.
        assert(QuestCodec::quest_variables(kDutyPatrol, quest_flags, objectives, {}, quest->instance).vars.size() == 25);
        // And the whole array, bit for bit, with the built item in its place.
        *held = built;
        same("joeva pkt2180 field 4 DutyPatrol", bits_of(QuestCodec::variables_array(*cache)), bits);
    }
    const auto unstuck =
        round_trip_cache("unstuck pkt3152 field 2", "verify-boards/fixtures/questcomp_field2_unstuck_tank_pkt3152");
    {
        // Some of its vectors are raw doubles (width 0), which the reader
        // must take as three 64-bit components to end where the cache does.
        size_t raw = 0;
        for (const auto& [id, q] : unstuck.changed) {
            raw += (q.marker.center.header & 63) == 0;
            for (const auto& o : q.objectives) raw += (o.location.header & 63) == 0;
        }
        std::cout << "unstuck pkt3152: " << unstuck.changed.size() << " quests, " << raw << " raw vectors\n";
        assert(unstuck.changed.size() == 24 && raw > 0);
    }
    const auto ember = round_trip_cache("emberspring pkt476 field 2",
                                       "verify-boards/fixtures/questcomp_field2_emberspring_revive_pkt476");
    {
        // Bonfire's two starter commissions, as retail holds them: one
        // objective, Local, the village's node, the zero marker.
        size_t bonfire = 0;
        for (const auto& [id, q] : ember.changed)
            if (q.record == 0x5429e9284b7400d3ULL || q.record == 0x5429e9284c0e00d5ULL) {
                ++bonfire;
                assert(q.objectives.size() == 1 && q.objectives[0].record == q.record + 1 && q.locality == 1 &&
                       q.node == 0x5429e82cb6570010ULL && q.marker.center.header == 65);
            }
        assert(bonfire == 2);
    }

    // ---- field 3, ObjectiveMarkerCache: retail's items and world entries -----
    {
        // The Emberspring revive's three Bonfire kill commissions (pkt476),
        // each [u32 ReplicationID][item], built from their values.
        const auto meta = read_meta("boards/fixtures/questcomp_field3_items_bonfire_emberspring_revive_pkt476");
        BunchWriter built;
        size_t requesters = 0;
        for (const auto& each : meta.at("items")) {
            const auto item = marker_item_of(each);
            assert(item.context == QuestGuid{} && !item.locations.empty());
            built.write_uint32(each.at("rid").get<uint32_t>());
            QuestCodec::write_objective_marker(built, item);
            // The requester is the objective's InstanceGuid in field 2.
            for (const auto& [id, q] : ember.changed)
                for (const auto& o : q.objectives)
                    if (o.record == item.objective) {
                        assert(o.instance == item.requester);
                        ++requesters;
                    }
        }
        same("pkt476 Bonfire field-3 items", bits_of(built),
             read_bits("boards/fixtures/questcomp_field3_items_bonfire_emberspring_revive_pkt476"));
        assert(requesters >= 2);
    }
    {
        // The same field's items 104-106: 1113's three Collect objectives
        // that count, each at its trackers -- the wax at the two Textile Mill
        // Vendors, the thread at the 29 weaving stations, the rucksack at the
        // two tailoring stations -- single points, SpecificLocations at
        // MinRadius (test_story_quests holds the story data to them).
        const auto meta = read_meta("boards/fixtures/questcomp_field3_items_1113_collect_emberspring_revive_pkt476");
        BunchWriter built;
        size_t requesters = 0, points = 0;
        for (const auto& each : meta.at("items")) {
            const auto item = marker_item_of(each);
            assert(item.context == QuestGuid{} && !item.locations.empty());
            for (const auto& m : item.locations) {
                assert(m.display == 0 && m.radius == 5000.0f && m.completes_goto && !m.override_set);
                ++points;
            }
            built.write_uint32(each.at("rid").get<uint32_t>());
            QuestCodec::write_objective_marker(built, item);
            for (const auto& [id, q] : ember.changed)
                for (const auto& o : q.objectives)
                    if (o.record == item.objective) {
                        assert(o.instance == item.requester);
                        ++requesters;
                    }
        }
        same("pkt476 1113 Collect field-3 items", bits_of(built),
             read_bits("boards/fixtures/questcomp_field3_items_1113_collect_emberspring_revive_pkt476"));
        assert(requesters == 3 && points == 2 + 29 + 2);
    }
    {
        // The same field's items 1 and 2: the two Gather commissions the
        // character holds (ANV Eastern Hemlock and Western Larch), items
        // with no cluster at all -- retail marks a Gather objective by
        // nothing (make_giver_fixtures.py cuts bits [129, 865)).
        const auto meta = read_meta("boards/fixtures/questcomp_field3_items_gather_emberspring_revive_pkt476");
        BunchWriter built;
        size_t requesters = 0;
        for (const auto& each : meta.at("items")) {
            const auto item = marker_item_of(each);
            assert(item.context == QuestGuid{} && item.locations.empty());
            built.write_uint32(each.at("rid").get<uint32_t>());
            QuestCodec::write_objective_marker(built, item);
            for (const auto& [id, q] : ember.changed)
                for (const auto& o : q.objectives)
                    if (o.record == item.objective) {
                        assert(o.instance == item.requester);
                        ++requesters;
                    }
        }
        same("pkt476 Gather field-3 items", bits_of(built),
             read_bits("boards/fixtures/questcomp_field3_items_gather_emberspring_revive_pkt476"));
        assert(meta.at("items").size() == 2 && requesters == 2);
    }
    {
        // unstuck pkt3152's whole field 3, 53 items: DBSCAN clusters
        // (display 1) and single points at MinRadius (display 0, 5000).
        const auto unstuck3 = round_trip_markers("unstuck pkt3152 field 3",
                                                 "boards/fixtures/questcomp_field3_worldentry_unstuck_tank_pkt3152");
        size_t circles = 0, points = 0;
        for (const auto& [id, item] : unstuck3.changed)
            for (const auto& m : item.locations) {
                circles += m.display == 1;
                points += m.display == 0 && m.radius == 5000.0f;
            }
        std::cout << "unstuck pkt3152 field 3: " << unstuck3.changed.size() << " items, " << circles << " circles, "
                  << points << " single points\n";
        assert(unstuck3.array_key == 54 && unstuck3.base_key == 0 && unstuck3.changed.size() == 53 && circles > 0 &&
               points > 0);
        const auto joeva3 = round_trip_markers("joeva pkt2180 field 3", "boards/fixtures/questcomp_field3_worldentry_joeva_pkt2180");
        assert(joeva3.base_key == 0 && !joeva3.changed.empty());
    }
    {
        // The derived Aven's End bandits: what 718 adds on a connection whose
        // field 3 is at key 0 (ak 1, bk 0, ReplicationID 1), and its delete.
        const auto meta = read_meta("boards/fixtures/derived/questcomp_field3_accept_avensend_bandits");
        QuestFastArray<QuestObjectiveMarkerWire> added;
        added.array_key = 1;
        added.base_key = 0;
        added.changed.push_back({1, marker_item_of(meta.at("item"))});
        assert(added.changed[0].second.objective == 0x5429e92db2870118ULL);
        same("derived field 3 accept", bits_of(QuestCodec::marker_cache(added)),
             read_bits("boards/fixtures/derived/questcomp_field3_accept_avensend_bandits"));
        QuestFastArray<QuestObjectiveMarkerWire> gone;
        gone.array_key = 2;
        gone.base_key = 1;
        gone.deleted = {1};
        same("derived field 3 delete", bits_of(QuestCodec::marker_cache(gone)),
             read_bits("boards/fixtures/derived/questcomp_field3_delete_avensend_bandits"));
        // A cluster with its override set is neither written nor read: its
        // payload is not known.
        auto overridden = added;
        overridden.changed[0].second.locations[0].override_set = true;
        bool threw = false;
        try {
            (void)QuestCodec::marker_cache(overridden);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // ---- a completion's deletes (pkt575) ------------------------------------
    {
        QuestFastArray<QuestInstanceWire> quests;
        quests.array_key = 52;
        quests.base_key = 51;
        quests.deleted = {7};
        QuestFastArray<QuestVariablesWire> vars;
        vars.array_key = 94;
        vars.base_key = 93;
        vars.deleted = {7};
        const auto f2 = QuestCodec::quest_cache(quests), f4 = QuestCodec::variables_array(vars);
        same("pkt575 field 2 delete", bits_of(f2), read_bits("boards/fixtures/questcomp_field2_delete_complete_pkt575"));
        same("pkt575 field 4 delete", bits_of(f4), read_bits("boards/fixtures/questcomp_field4_delete_complete_pkt575"));
        same("pkt575 block", bits_of(QuestCodec::fields({{2, &f2}, {4, &f4}})),
             read_bits("boards/fixtures/questcomp_block_delete_complete_pkt575"));
    }

    // ---- field 5, QuestGiverInfos: the client's own leaves, and retail's -----
    {
        // The leaves in their order (class_registration.py members
        // FDesignDataObjectIdFQuestGiverInfoMapElement): QuestGiverId's Guid,
        // TypeId, Name; QuestFlavor; MapRegistrationId's three; Key's three. A
        // Name of NAME_None is [1 hardcoded][SIP 0]; an EQuestFlavor 4 bits.
        // Written out by hand here, LSB first, so the order is the test's and
        // not the codec's.
        const auto lsb = [](uint64_t value, int n) {
            std::string out;
            for (int i = 0; i < n; ++i) out.push_back(((value >> i) & 1) ? '1' : '0');
            return out;
        };
        const auto none = std::string("1") + lsb(0, 8);
        const uint64_t ironhand = 0x5429e888ef0d001fULL, light_map = 0x5429e92dce47032eULL;
        QuestGiverInfoWire item;
        item.key = {ironhand, QuestCodec::kPopulationInstanceType, {}};
        item.giver = item.key;
        item.flavor = QuestCodec::kFlavorQuest;
        item.map_registration = {light_map, QuestCodec::kMapRegistrationType, {}};
        QuestFastArray<QuestGiverInfoWire> array;
        array.array_key = 1;
        array.base_key = 0;
        array.changed.push_back({1, item});
        const auto built = bits_of(QuestCodec::giver_infos(array));
        const auto id = [&](uint64_t guid, uint64_t type) { return lsb(guid, 64) + lsb(type, 64) + none; };
        const std::string expected = "1" + lsb(1, 32) + lsb(0, 32) + lsb(0, 32) + lsb(1, 32) + lsb(1, 32) +
                                     id(ironhand, QuestCodec::kPopulationInstanceType) + lsb(0, 4) +
                                     id(light_map, QuestCodec::kMapRegistrationType) +
                                     id(ironhand, QuestCodec::kPopulationInstanceType);
        same("field 5 add", built, expected);
        assert(built.size() == 129 + 32 + 415);
        const auto bytes = bytes_of(built);
        const auto read = QuestCodec::read_giver_infos(bytes.data(), built.size());
        assert(read && read->array_key == 1 && read->base_key == 0 && read->deleted.empty() &&
               read->changed.size() == 1 && read->changed[0].first == 1 && read->changed[0].second == item);

        // A marker taken down: the same item changed to no map registration
        // and the client's own default flavour (None), as the client empties
        // the NPC's QuestMapRegistrationIds only for a zero one.
        QuestGiverInfoWire cleared = item;
        cleared.flavor = QuestCodec::kFlavorNone;
        cleared.map_registration = {0, QuestCodec::kMapRegistrationType, {}};
        QuestFastArray<QuestGiverInfoWire> later;
        later.array_key = 2;
        later.base_key = 1;
        later.changed.push_back({1, cleared});
        const auto down = bits_of(QuestCodec::giver_infos(later));
        same("field 5 cleared", down.substr(129 + 32 + 137, 4 + 64), lsb(7, 4) + lsb(0, 64));
        const auto down_bytes = bytes_of(down);
        const auto again = QuestCodec::read_giver_infos(down_bytes.data(), down.size());
        assert(again && again->changed.size() == 1 && again->changed[0].second == cleared);
        // A name that is not NAME_None travels as its text and number.
        QuestGiverInfoWire named = item;
        named.key.name = {false, 0, "Ironhand", 0};
        QuestFastArray<QuestGiverInfoWire> with_name;
        with_name.array_key = 1;
        with_name.changed.push_back({3, named});
        const auto named_bits = bits_of(QuestCodec::giver_infos(with_name));
        const auto named_bytes = bytes_of(named_bits);
        const auto named_back = QuestCodec::read_giver_infos(named_bytes.data(), named_bits.size());
        assert(named_back && named_back->changed[0].second == named);
        // One bit short is not read.
        assert(!QuestCodec::read_giver_infos(bytes.data(), built.size() - 1));
        // The block: field 5 as SerializeInt(5, 16), then the payload's SIP size.
        const auto f5 = QuestCodec::giver_infos(array);
        const auto block = bits_of(QuestCodec::fields({{QuestCodec::kGiverInfosField, &f5}}));
        same("field 5 header", block.substr(0, 4 + 16), lsb(5, 4) + lsb(0x81, 8) + lsb(0x08, 8));
        assert(block.substr(20) == built);
        bool threw = false;
        try {
            QuestGiverInfoWire wide = item;
            wide.flavor = 16;
            QuestFastArray<QuestGiverInfoWire> bad;
            bad.changed.push_back({1, wide});
            (void)QuestCodec::giver_infos(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Retail's (design generator): the
        // Emberspring revive's world entry, twelve givers against base 0, and
        // pkt1105's one more -- each read to its last bit and written back. In
        // every item the key and QuestGiverId are the giver's population
        // instance, the flavour Quest, the MapRegistrationId a MapRegistration
        // record, every Name NAME_None; ReplicationIDs from 1.
        struct Retail { const char* path; uint32_t ak, bk; size_t items; uint32_t first; };
        for (const auto& r : {Retail{"boards/fixtures/questcomp_field5_worldentry_emberspring_revive_pkt476", 13, 0, 12, 1},
                              Retail{"boards/fixtures/questcomp_field5_add_emberspring_revive_pkt1105", 15, 13, 1, 13}}) {
            const auto bits = read_bits(r.path);
            const auto data = bytes_of(bits);
            const auto givers = QuestCodec::read_giver_infos(data.data(), bits.size());
            if (!givers) std::fprintf(stderr, "[FAIL] %s: not read\n", r.path);
            assert(givers && givers->array_key == r.ak && givers->base_key == static_cast<int32_t>(r.bk) &&
                   givers->deleted.empty() && givers->changed.size() == r.items);
            uint32_t rid = r.first;
            for (const auto& [id, g] : givers->changed) {
                assert(id == rid++);
                assert(g.key == g.giver && g.key.type == QuestCodec::kPopulationInstanceType && g.key.guid &&
                       g.flavor == QuestCodec::kFlavorQuest && g.map_registration.guid &&
                       g.map_registration.type == QuestCodec::kMapRegistrationType && g.key.name == QuestFName{} &&
                       g.map_registration.name == QuestFName{});
            }
            same(r.path, bits_of(QuestCodec::giver_infos(*givers)), bits);
        }
        // pkt1105's giver: a Town Crier (NodeHelper_Layout_Coastal_A), shown
        // as Node_TownCrier.
        {
            const auto bits = read_bits("boards/fixtures/questcomp_field5_add_emberspring_revive_pkt1105");
            const auto data = bytes_of(bits);
            const auto add = QuestCodec::read_giver_infos(data.data(), bits.size());
            assert(add->changed[0].second.key.guid == 0x5429e88778ce0006ULL &&
                   add->changed[0].second.map_registration.guid == 0x5429e86e77a20003ULL);
            assert(bits.size() == 576 && bits == bits_of(QuestCodec::giver_infos(*add)));
        }
    }

    // ---- the verifier's derived Aven's End bandits items --------------------
    {
        const uint64_t quest = 0x5429e92db2870117ULL, objective = 0x5429e92db2870118ULL;
        const QuestGuid key{0x51A51A51u, 1, 2, 3};
        struct Case { const char* name; int32_t count; bool done; uint32_t ak, bk; };
        for (const auto& c : {Case{"accept", 0, false, 2, 1}, Case{"progress2", 2, false, 3, 2},
                              Case{"complete", 4, true, 3, 2}}) {
            QuestFlags q;
            q.completed = c.done;
            ObjectiveFlags o;
            o.count = c.count;
            o.completed = o.succeeded = c.done;
            o.active = !c.done;
            QuestFastArray<QuestVariablesWire> array;
            array.array_key = c.ak;
            array.base_key = static_cast<int32_t>(c.bk);
            array.changed.push_back({1, QuestCodec::variables(quest, objective, q, o, key)});
            same(c.name, bits_of(QuestCodec::variables_array(array)),
                 read_bits(std::string("verify-boards/fixtures/rqv_avensend_bandits_") + c.name));
        }
    }

    // ---- the toasts ----------------------------------------------------------
    {
        for (const auto* path : {"boards/fixtures/field115_quest_toast_started_rottenrogues_pkt202",
                                 "boards/fixtures/field115_pkt575_complete",
                                 "boards/fixtures/field115_quest_toast_abandoned_pkt152",
                                 "boards/fixtures/field115_pkt532_complete"}) {
            const auto meta = read_meta(path);
            const auto& d = meta.at("decoded");
            const auto& c = d.at("changed").at(0).at(1);
            Callout callout;
            callout.title = c.at("title").get<std::string>();
            callout.localized_table = c.at("lm_table").get<std::string>();
            callout.localized_key = c.at("lm_key").get<std::string>();
            for (const auto& arg : c.at("lm_format"))
                callout.format_args.push_back({arg.at(0).get<std::string>(), arg.at(1).get<std::string>()});
            callout.type = c.at("type").get<uint8_t>();
            callout.chat_category = c.at("chat").get<uint8_t>();
            callout.toast_record = c.at("toast").get<uint64_t>();
            callout.creation_ticks = c.at("created").get<uint64_t>();
            callout.key = guid_of(c.at("key"));
            same(path,
                 bits_of(CalloutCodec::added(d.at("ak").get<uint32_t>(), d.at("bk").get<int32_t>(),
                                             d.at("changed").at(0).at(0).get<uint32_t>(), callout)),
                 read_bits(path));
        }
    }

    // ---- 718, 719, 374 ------------------------------------------------------
    {
        const auto bits = read_bits("boards/fixtures/rpc718_accept_commission_rottenrogues_pkt147");
        const auto bytes = bytes_of(bits);
        const auto guid = CommissionBoardCodec::read_guid_parameter(bytes.data(), bytes.size(), 0, bits.size());
        assert(guid && (*guid == QuestGuid{0xb634d389u, 0x6a5f4a42u, 0x9875aac7u, 0x5883cdedu}));
        same("718", bits_of(CommissionBoardCodec::guid_parameter(*guid)), bits);
    }
    {
        const auto bits = read_bits("boards/fixtures/rpc719_complete_commission_pkt525");
        const auto bytes = bytes_of(bits);
        const auto guid = CommissionBoardCodec::read_guid_parameter(bytes.data(), bytes.size(), 0, bits.size());
        assert(guid && (*guid == QuestGuid{0x34fda1c1u, 0x16434df4u, 0x86beeb55u, 0x9c5ed164u}));
        same("719", bits_of(CommissionBoardCodec::guid_parameter(*guid)), bits);
    }
    {
        const auto bits = read_bits("boards/fixtures/rpc374_abandon_quests_pkt129");
        const auto bytes = bytes_of(bits);
        const auto abandon = CommissionBoardCodec::read_abandon(bytes.data(), bytes.size(), 0, bits.size());
        assert(abandon && abandon->quests.size() == 1 && abandon->state == 7);
        same("374", bits_of(CommissionBoardCodec::abandon_parameters(*abandon)), bits);
    }
    // 190 has no parameters (rottenrogues pkt95).
    assert(CommissionBoardCodec::open_board_dialog_parameters().bit_pos() == 0);
    // 191, the lane's derived bits for Bonfire (the shape of 189).
    same("191", bits_of(CommissionBoardCodec::open_turn_in_window_parameters(0x5429e82cb6570010ULL)),
         read_bits("boards/fixtures/derived/rpc191_open_turnin_window_bonfire"));
    // 994: the lane's derived example read and written back; 295 is the same.
    {
        const auto bits = read_bits("boards/fixtures/derived/rpc994_turn_in_items_example");
        const auto bytes = bytes_of(bits);
        const auto request = CommissionBoardCodec::read_turn_in(bytes.data(), bytes.size(), 0, bits.size());
        assert(request && request->quest_record && !request->deliveries.empty());
        same("994", bits_of(CommissionBoardCodec::turn_in_parameters(*request)), bits);
    }

    // ---- handle 56: the verifier's derived list, layout only ----------------
    {
        const auto bits = read_bits("verify-boards/fixtures/current_commission_board_avensend_h56");
        const auto bytes = bytes_of(bits);
        const auto list = CommissionBoardCodec::read_list_payload(bytes.data(), bits.size());
        assert(list && list->node == 0x5429e8fe34900000ULL && list->board_record == 0x5429e92d97830001ULL &&
               list->previews.size() == 4 && list->previews[0].quest == 0x5429e92db2870117ULL &&
               list->previews[0].objectives == std::vector<uint64_t>{0x5429e92db2870118ULL} &&
               list->previews[0].reward.items.size() == 2 && list->previews[0].reward.node_xp == 270);
        same("handle 56", bits_of(CommissionBoardCodec::list_payload(*list)), bits);
        // The block the controller channel carries it in.
        const auto block = bits_of(CommissionBoardCodec::list_block(*list));
        assert(block.substr(0, 2) == "11" && block.substr(block.size() - bits.size()) == bits);
    }

    // ---- one builder: a quest's variables are written in QuestCodec::quest_variables and nowhere else ---------------------------------
    // Field 4's shape (the quest's four, seven for each objective in the quest's order, the quest's locals last) is written in one place,
    // which QuestCodec::variables (the one-objective wrapper: pkt202, pkt249), the commissions' (commission_variables_wire, a second
    // objective included) and the story quests' (story_variables_wire) all call. A second copy that wrote the same bits today would drift
    // from the first, and the bits cannot show it: the sources are read (tests/source_pins.h). Two builders outside the boards are the
    // known exceptions and are named here so that a THIRD shows: the Destinies' own seven (features/destinies/wire/destiny_quest_wire.cpp,
    // variables_of) and the caravan quest's 18, two QuestCodec::variables calls joined with the second's four dropped
    // (features/caravans/wire/caravan_open_codec.cpp, quest_variables), the join the two-objective commissions made until they handed
    // their objectives to quest_variables.
    {
        const std::filesystem::path root = AOC_REPO_ROOT;
        const auto header = source_pins::without_comments(source_pins::read_source(root / "src/protocol/emit/quest_codec.h"));
        const auto variables = source_pins::between(header, "static QuestVariablesWire variables(", "static QuestVariablesWire quest_variables(",
                                                    "QuestCodec::variables");
        source_pins::pin(source_pins::has(variables, "quest_variables(") && !source_pins::has(variables, "variable_name(") &&
                             !source_pins::has(variables, "cityhash64("),
                         "QuestCodec::variables writes the variables itself and does not hand them to quest_variables");
        const auto builder = source_pins::without_comments(source_pins::read_source(root / "src/protocol/emit/quest_codec.cpp"));
        source_pins::pin(source_pins::has(builder, "QuestCodec::quest_variables(") && source_pins::has(builder, "\"Succeeded\""),
                         "quest_codec.cpp no longer defines quest_variables with the objective's seven");
        const auto story = source_pins::without_comments(source_pins::read_source(root / "src/world/story_quest_state.h"));
        const auto story_wire = source_pins::between(story, "story_variables_wire(const StoryQuestInstance& instance,", "inline bool story_marker_shown(",
                                                     "story_variables_wire");
        source_pins::pin(source_pins::has(story_wire, "QuestCodec::quest_variables(") && !source_pins::has(story_wire, "variable_name(") &&
                             !source_pins::has(story_wire, "cityhash64(") && !source_pins::has(story_wire, "\"Completed\""),
                         "story_variables_wire writes the variables itself (a second copy of quest_variables) and does not call it");
        const auto commissions = source_pins::without_comments(source_pins::read_source(root / "src/world/commission_state.cpp"));
        const auto commission_wires = source_pins::between(commissions, "commission_variables_wire(const CommissionInstance& instance,",
                                                           "commission_board_list(", "commission_variables_wire");
        source_pins::pin(source_pins::has(commission_wires, "QuestCodec::quest_variables(") && !source_pins::has(commission_wires, "QuestCodec::variables(") &&
                             !source_pins::has(commission_wires, "begin() + 4") && !source_pins::has(commission_wires, "variable_name(") &&
                             !source_pins::has(commission_wires, "cityhash64("),
                         "commission_variables_wire writes the variables itself, or joins two QuestCodec::variables builds, and does not hand its objectives to quest_variables");
        // Every file under src/ (the tests aside) that names a variable and spells an objective's "Succeeded" builds the seven: two, and
        // those are the builder and the Destinies' older copy.
        // And the other way to build them twice, joining two QuestCodec::variables calls minus the second's four (`begin() + 4`): one file.
        std::set<std::string> builders, joins;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "src")) {
            if (!entry.is_regular_file()) continue;
            const auto extension = entry.path().extension().string();
            if (extension != ".h" && extension != ".cpp" && extension != ".inl") continue;
            const auto relative = std::filesystem::relative(entry.path(), root).generic_string();
            if (relative.rfind("src/tests/", 0) == 0) continue;
            const auto text = source_pins::without_comments(source_pins::read_source(entry.path()));
            if (source_pins::has(text, "variable_name(") && source_pins::has(text, "\"Succeeded\"")) builders.insert(relative);
            if (source_pins::has(text, "QuestCodec::variables(") && source_pins::has(text, "begin() + 4")) joins.insert(relative);
        }
        const std::set<std::string> known{"src/protocol/emit/quest_codec.cpp", "src/features/destinies/wire/destiny_quest_wire.cpp"};
        std::string found;
        for (const auto& each : builders) found += " " + each;
        source_pins::pin(builders == known, "a file other than quest_codec.cpp and the Destinies' older copy builds an objective's seven variables", found);
        const std::set<std::string> known_joins{"src/features/caravans/wire/caravan_open_codec.cpp"};
        std::string joined;
        for (const auto& each : joins) joined += " " + each;
        source_pins::pin(joins == known_joins, "a file other than the caravan quest's joins two QuestCodec::variables builds instead of calling quest_variables", joined);
    }

    std::cout << "test_quest_codec: ok (22 keys, 4 field-2 caches, field 3's 5 fixtures, field 4, deletes, field 5's "
                 "layout and 2 fixtures, 4 toasts, 7 RPCs, handle 56)\n";
    return 0;
}
