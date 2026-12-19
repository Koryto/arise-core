// Unit tests for RelicToastCodec (controller RPCs 276 and 277), NodeSettings::relic_spawns,
// and RelicWorldSpawns (30m rally countdown, QuantityLimit reservation, GameState field-32
// map markers, and ground cargo lifecycle).
#include "features/dynamic_events/wire/global_quest_codec.h"
#include "features/nodes/data/node_settings.h"
#include "features/nodes/net/relic_world_spawns.h"
#include "features/nodes/wire/relic_toast_codec.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

using namespace std::chrono_literals;
using aoc::dynamic_events::GlobalQuestChange;
using aoc::dynamic_events::GlobalQuestCodec;
using aoc::net::GroundRelicCrate;
using aoc::net::PendingRelicSpawn;
using aoc::net::RelicWorldSpawns;
using aoc::protocol::emit::RelicToastCodec;
using aoc::protocol::emit::RelicToastParams;
using aoc::world::NodeSettings;

void test_toast_codec() {
    static_assert(RelicToastCodec::kClientShowRelicPickedUpByCaravanToastField == 276);
    static_assert(RelicToastCodec::kClientShowRelicSpawnToastField == 277);

    // Default (all zero) omits all three int64 parameters -> 3 clear present bits.
    {
        const RelicToastParams empty{};
        const auto bits = RelicToastCodec::encode(empty);
        assert(bits.bit_pos() == 3);
        const auto decoded = RelicToastCodec::decode(bits.data(), bits.bit_pos(), 0);
        assert(decoded.has_value() && *decoded == empty);
    }

    // ZOI + POI + RelicRecordId round-trips bit-exactly.
    {
        const RelicToastParams full{
            static_cast<int64_t>(0x5429e5cf56220001ULL),
            static_cast<int64_t>(0x5429e70000001234ULL),
            static_cast<int64_t>(0x5429e7d325810003ULL),
        };
        const auto bits = RelicToastCodec::encode(full);
        assert(bits.bit_pos() == 3 + 3 * 64);
        const auto decoded = RelicToastCodec::decode(bits.data(), bits.bit_pos(), 0);
        assert(decoded.has_value() && *decoded == full);
    }

    // Partial parameters (no POI) omit only the zero field.
    {
        const RelicToastParams zoi_and_relic{
            static_cast<int64_t>(0x5429e5cf56220001ULL),
            0,
            static_cast<int64_t>(0x5429e842f32f6259ULL),
        };
        const auto bits = RelicToastCodec::encode(zoi_and_relic);
        assert(bits.bit_pos() == 3 + 2 * 64);
        const auto decoded = RelicToastCodec::decode(bits.data(), bits.bit_pos(), 0);
        assert(decoded.has_value() && *decoded == zoi_and_relic);
    }

    // Truncated buffer is rejected cleanly.
    {
        const RelicToastParams full{1, 2, 3};
        const auto bits = RelicToastCodec::encode(full);
        assert(!RelicToastCodec::decode(bits.data(), bits.bit_pos() - 1, 0).has_value());
    }
}

void test_node_settings_relic_spawns() {
    const std::filesystem::path root(AOC_REPO_ROOT);
    const auto shipped = NodeSettings::load(root / "config" / "nodes.json");
    assert(shipped.relic_spawns.enabled);
    assert(shipped.relic_spawns.rally_seconds == 1800);
    assert(shipped.relic_spawns.ground_lifetime_seconds == 3600);
    assert(shipped.relic_spawns.map_marker);
    assert(shipped.relic_spawns.map_marker_radius_cm == 20000.0f);

    // Temp file validation: negative rally_seconds and non-positive ground_lifetime_seconds / map_marker_radius_cm
    // reject the file and fall back to NodeSettings{} defaults (minimum_level == 0).
    const auto tmp = std::filesystem::temp_directory_path() / "aoc_test_relic_spawn_settings.json";
    const auto write_json = [&](const char* body) {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << body;
    };
    {
        write_json(R"({"minimum_level": 5, "relic_spawns": {"rally_seconds": -1}})");
        const auto loaded = NodeSettings::load(tmp);
        assert(loaded.minimum_level == 0);
        assert(loaded.relic_spawns == aoc::world::RelicSpawnRules{});
    }
    {
        write_json(R"({"minimum_level": 5, "relic_spawns": {"ground_lifetime_seconds": 0}})");
        const auto loaded = NodeSettings::load(tmp);
        assert(loaded.minimum_level == 0);
        assert(loaded.relic_spawns == aoc::world::RelicSpawnRules{});
    }
    {
        write_json(R"({"minimum_level": 5, "relic_spawns": {"map_marker_radius_cm": 0}})");
        const auto loaded = NodeSettings::load(tmp);
        assert(loaded.minimum_level == 0);
        assert(loaded.relic_spawns == aoc::world::RelicSpawnRules{});
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

void test_world_spawn_lifecycle_and_markers() {
    RelicWorldSpawns spawns;
    aoc::world::RelicSpawnRules rules;
    rules.enabled = true;
    rules.rally_seconds = 1800;
    rules.ground_lifetime_seconds = 3600;
    rules.map_marker = true;
    rules.map_marker_radius_cm = 20000.0f;
    spawns.configure(rules);

    const auto t0 = RelicWorldSpawns::Clock::now();
    PendingRelicSpawn stinger;
    stinger.relic_id = 0x5429e7d325810003ULL;
    stinger.item_id = 0x5429e7d325810004ULL;
    stinger.relic_name = "Relic_TelsaulaStinger";
    stinger.display_name = "Telsaula Stinger";
    stinger.x_cm = -612000.0;
    stinger.y_cm = 492000.0;
    stinger.z_cm = 14500.0;
    stinger.zoi_id = 0x5429e5cf56220010ULL;
    stinger.zone_label = "Joeva";
    stinger.start_sync_seconds = 12345.5;

    const auto& queued = spawns.start_rally(stinger, t0);
    assert(queued.id == 1);
    assert(queued.marker_guid != (std::array<uint32_t, 4>{}));
    const auto original_marker = queued.marker_guid;

    // Pending rally reserves QuantityLimit until the ground crate takes over.
    assert(spawns.pending_item_count(stinger.item_id) == 1);
    assert(spawns.pending_item_count(0xdeadbeefULL) == 0);
    assert(spawns.has_map_markers());

    // Map marker encodes cleanly as a GameState field-32 FastArray delta.
    const auto markers_during_rally = spawns.global_quest_items();
    assert(markers_during_rally.size() == 1);
    assert(markers_during_rally[0].record == RelicWorldSpawns::kMapMarkerQuestRecord);
    assert(markers_during_rally[0].instance == original_marker);
    assert(markers_during_rally[0].location == stinger.zoi_id);
    assert(markers_during_rally[0].marker.has_value());
    assert(*markers_during_rally[0].marker ==
           aoc::protocol::emit::QuestCodec::quantize(stinger.x_cm, stinger.y_cm,
                                                     stinger.z_cm + RelicWorldSpawns::kMapMarkerLiftCm));
    {
        const std::vector<GlobalQuestChange> changes{GlobalQuestCodec::change(1, markers_during_rally[0])};
        const auto payload = GlobalQuestCodec::delta(1, 0, {}, changes);
        const auto round_trip = GlobalQuestCodec::read_payload(payload.data(), payload.byte_size(), 0, payload.bit_pos());
        assert(round_trip.has_value());
        assert(round_trip->changed.size() == 1);
        assert(round_trip->changed[0].item == markers_during_rally[0]);
    }

    // Not due at 29m59s; due at 30m00s.
    assert(spawns.take_due(t0 + 1799s).empty());
    assert(spawns.pending_item_count(stinger.item_id) == 1);

    const auto due = spawns.take_due(t0 + 1800s);
    assert(due.size() == 1);
    assert(due[0].relic_id == stinger.relic_id);
    // Once popped from pending_, DroppedCrates owns the count in GameServer::runtime_relic_item_count.
    assert(spawns.pending_item_count(stinger.item_id) == 0);

    // Ground crate keeps the same marker_guid so field 32 updates in place without flicker.
    GroundRelicCrate ground;
    ground.crate_serial = 42;
    ground.relic_id = due[0].relic_id;
    ground.item_id = due[0].item_id;
    ground.relic_name = due[0].relic_name;
    ground.display_name = due[0].display_name;
    ground.x_cm = due[0].x_cm;
    ground.y_cm = due[0].y_cm;
    ground.z_cm = due[0].z_cm - 50.0;
    ground.zoi_id = due[0].zoi_id;
    ground.zone_label = due[0].zone_label;
    ground.marker_guid = due[0].marker_guid;
    ground.start_sync_seconds = due[0].start_sync_seconds;
    ground.spawned_at = t0 + 1800s;
    ground.expires_at = t0 + 5400s;
    spawns.note_ground_crate(ground);

    assert(spawns.is_relic_ground_crate(42));
    assert(!spawns.is_relic_ground_crate(43));
    const auto markers_on_ground = spawns.global_quest_items();
    assert(markers_on_ground.size() == 1);
    assert(markers_on_ground[0].instance == original_marker);

    // Caravan pickup removes the ground crate and clears the map marker.
    const auto picked = spawns.take_ground_by_serial(42);
    assert(picked.has_value() && picked->relic_id == stinger.relic_id);
    assert(!spawns.is_relic_ground_crate(42));
    assert(!spawns.has_map_markers());
    assert(spawns.global_quest_items().empty());

    // rush_all expires pending timers immediately.
    (void)spawns.start_rally(stinger, t0 + 2000s);
    assert(spawns.take_due(t0 + 2001s).empty());
    assert(spawns.rush_all(t0 + 2001s) == 1);
    assert(spawns.take_due(t0 + 2001s).size() == 1);
}

void test_event_title_formatting() {
    assert(RelicWorldSpawns::event_title("Telsaula Stinger") == "Relic: Telsaula Stinger");
    assert(RelicWorldSpawns::event_title("  Eskra Owl  ") == "Relic: Eskra Owl");
    assert(RelicWorldSpawns::event_title("Relic: Golgora Heart") == "Relic: Golgora Heart");
    assert(RelicWorldSpawns::event_title("relic:Golgora Heart") == "Relic: Golgora Heart");
    assert(RelicWorldSpawns::event_title("") == "Relic");
    assert(RelicWorldSpawns::event_title("   ") == "Relic");
    assert(RelicWorldSpawns::event_title("Relic:   ") == "Relic");
}

}  // namespace

int main() {
    test_toast_codec();
    test_node_settings_relic_spawns();
    test_world_spawn_lifecycle_and_markers();
    test_event_title_formatting();
    std::cout << "test_relic_world_spawns: all checks passed\n";
    return 0;
}
