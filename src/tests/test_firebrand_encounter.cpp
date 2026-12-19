// End-to-end unit tests for FirebrandEncounterService (features/world_bosses/net/firebrand_encounter.h)
// over a lightweight fake IFirebrandSink (zero GameServer link dependency).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/world_bosses/net/firebrand_encounter.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace aoc::world_bosses;
using Clock = FirebrandEncounterService::Clock;
using DragonState = aoc::world::NpcDragonState;

constexpr uint64_t kBoss = 0x5000ULL;

Clock::duration dur_s(double seconds) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

struct FakeZone {
    uint64_t handle = 0;
    uint64_t owner = 0;
    uint64_t source_ability_id = 0;
    uint64_t record_id = 0;
    double x = 0.0, y = 0.0, z = 0.0;
    bool paused = false;
    bool faded = false;
};

struct FakeMinion {
    uint64_t actor = 0;
    uint64_t owner = 0;
    std::string class_path;
    int32_t level = 0;
    int32_t elite_rank = 0;
    double x = 0.0, y = 0.0, z = 0.0, yaw = 0.0;
    bool alive = true;
};

struct PlayerHitRecord {
    Clock::time_point at{};
    uint64_t boss = 0;
    std::string key;
    uint64_t ability_id = 0;
    uint64_t hit_id = 0;
};

struct NpcHitRecord {
    Clock::time_point at{};
    uint64_t boss = 0;
    uint64_t target = 0;
    uint64_t ability_id = 0;
    uint64_t hit_id = 0;
};

struct TargetabilityRecord {
    uint64_t boss = 0;
    bool invulnerable = false;
    bool not_targetable = false;
};

struct MoveRecord {
    Clock::time_point at{};
    uint64_t boss = 0;
    double x = 0.0, y = 0.0, z = 0.0, yaw = 0.0;
    double vx = 0.0, vy = 0.0, vz = 0.0;
    bool moving = false;
    bool airborne = false;
};

struct WalkRecord {
    Clock::time_point at{};
    uint64_t boss = 0;
    double x = 0.0, y = 0.0, z = 0.0;
    double arrival_cm = 0.0;
};

struct ClearedEffectRecord {
    uint64_t boss = 0;
    uint64_t target = 0;
    uint64_t effect_id = 0;
};

struct FakeFirebrandSink final : IFirebrandSink {
    Clock::time_point now = Clock::time_point{} + std::chrono::hours(1);
    BossTransform boss{10000.0, 20000.0, 500.0, 0.0, true};
    std::vector<HatedPlayer> hated;
    std::map<uint64_t, FakeZone> zones;
    std::map<uint64_t, FakeMinion> minions;
    uint64_t next_zone = 0x9000ULL;
    uint64_t next_minion = 0x7000ULL;
    uint64_t flame_patch_record_id = 0x5429e5c4b5f90000ULL;

    std::vector<PlayerHitRecord> player_hits;
    std::vector<NpcHitRecord> npc_hits;
    std::vector<TargetabilityRecord> targetability_log;
    std::vector<MoveRecord> move_log;
    std::vector<WalkRecord> walk_log;
    std::vector<ClearedEffectRecord> cleared_effects;
    bool invulnerable = false;
    bool not_targetable = false;

    uint64_t add_flame_patch(double x, double y, double z, bool paused = false) {
        const uint64_t h = next_zone++;
        zones.emplace(h, FakeZone{h, kBoss, 0, flame_patch_record_id, x, y, z, paused, false});
        return h;
    }

    BossTransform boss_transform(uint64_t boss_actor) const override {
        return boss_actor == kBoss ? boss : BossTransform{};
    }
    std::vector<HatedPlayer> hated_players(uint64_t boss_actor) const override {
        return boss_actor == kBoss ? hated : std::vector<HatedPlayer>{};
    }
    std::vector<OwnedFlamePatch> owned_flame_patches(uint64_t boss_actor) const override {
        std::vector<OwnedFlamePatch> out;
        for (const auto& [h, z] : zones) {
            if (z.owner == boss_actor && z.record_id == flame_patch_record_id && !z.faded) {
                out.push_back(OwnedFlamePatch{h, z.x, z.y, z.z});
            }
        }
        return out;
    }
    void land_hit_on_player(uint64_t boss_actor, const std::string& player_key, uint64_t ability_id,
                            uint64_t hit_id) override {
        player_hits.push_back(PlayerHitRecord{now, boss_actor, player_key, ability_id, hit_id});
    }
    void land_hit_on_npc(uint64_t boss_actor, uint64_t target_actor, uint64_t ability_id,
                         uint64_t hit_id) override {
        npc_hits.push_back(NpcHitRecord{now, boss_actor, target_actor, ability_id, hit_id});
        if (hit_id == 0x5429e66b0059015fULL || hit_id == 0x5429e8c83a1600ffULL) {
            if (auto it = minions.find(target_actor); it != minions.end()) it->second.alive = false;
        }
    }
    uint64_t spawn_zone(uint64_t boss_actor, uint64_t source_ability_id, uint64_t record_id,
                        double x, double y, double z, bool paused) override {
        const uint64_t h = next_zone++;
        zones.emplace(h, FakeZone{h, boss_actor, source_ability_id, record_id, x, y, z, paused, false});
        return h;
    }
    void set_zone_paused(uint64_t zone_handle, bool paused) override {
        if (auto it = zones.find(zone_handle); it != zones.end()) it->second.paused = paused;
    }
    void fade_zone(uint64_t zone_handle) override {
        if (auto it = zones.find(zone_handle); it != zones.end()) it->second.faded = true;
    }
    uint64_t spawn_minion(uint64_t boss_actor, const std::string& class_path, int32_t level, int32_t elite_rank,
                          double x, double y, double z, double yaw_deg) override {
        const uint64_t actor = next_minion++;
        minions.emplace(actor, FakeMinion{actor, boss_actor, class_path, level, elite_rank, x, y, z, yaw_deg, true});
        return actor;
    }
    bool npc_alive(uint64_t npc_actor) const override {
        const auto it = minions.find(npc_actor);
        return it != minions.end() && it->second.alive;
    }
    void set_boss_targetability(uint64_t boss_actor, bool invuln, bool untarget) override {
        invulnerable = invuln;
        not_targetable = untarget;
        targetability_log.push_back(TargetabilityRecord{boss_actor, invuln, untarget});
    }
    void move_boss(uint64_t boss_actor, double x, double y, double z, double yaw_deg,
                   double vx, double vy, double vz, bool moving, bool airborne = false) override {
        boss.x = x;
        boss.y = y;
        boss.z = z;
        boss.yaw_deg = yaw_deg;
        move_log.push_back(MoveRecord{now, boss_actor, x, y, z, yaw_deg, vx, vy, vz, moving, airborne});
    }
    void walk_boss_to(uint64_t boss_actor, double x, double y, double z, double arrival_cm) override {
        walk_log.push_back(WalkRecord{now, boss_actor, x, y, z, arrival_cm});
    }
    void clear_npc_effect(uint64_t boss_actor, uint64_t target_actor, uint64_t effect_id) override {
        cleared_effects.push_back(ClearedEffectRecord{boss_actor, target_actor, effect_id});
    }
};

void step_to(FirebrandEncounterService& svc, FakeFirebrandSink& sink, DragonState& dragon, Clock::time_point target,
             double step_s = 0.05) {
    while (sink.now < target) {
        sink.now = std::min(target, sink.now + dur_s(step_s));
        svc.tick(kBoss, sink.now, dragon);
    }
}

void test_barrage_target_count_formula() {
    assert(FirebrandEncounterService::compute_barrage_target_count(0, 12, 24, 0.3) == 0);
    assert(FirebrandEncounterService::compute_barrage_target_count(5, 12, 24, 0.3) == 5);
    assert(FirebrandEncounterService::compute_barrage_target_count(12, 12, 24, 0.3) == 12);
    assert(FirebrandEncounterService::compute_barrage_target_count(30, 12, 24, 0.3) == 12);
    assert(FirebrandEncounterService::compute_barrage_target_count(50, 12, 24, 0.3) == 15);
    assert(FirebrandEncounterService::compute_barrage_target_count(80, 12, 24, 0.3) == 24);
    assert(FirebrandEncounterService::compute_barrage_target_count(100, 12, 24, 0.3) == 24);
    std::cout << "  [ok] FlameBarrage target count formula min(max(12, trunc(n*0.3)), n, 24)\n";
}

void test_flame_barrage_stagger_and_range() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 42u);
    DragonState dragon;
    // 50 hated players inside 5500 cm (15 without bomb, 35 with bomb), plus 5 out of range (> 5500 cm).
    for (int i = 0; i < 15; ++i) {
        sink.hated.push_back(HatedPlayer{"fresh_" + std::to_string(i), sink.boss.x + 1000.0, sink.boss.y, sink.boss.z, false});
    }
    for (int i = 0; i < 35; ++i) {
        sink.hated.push_back(HatedPlayer{"bombed_" + std::to_string(i), sink.boss.x + 2000.0, sink.boss.y, sink.boss.z, true});
    }
    for (int i = 0; i < 5; ++i) {
        sink.hated.push_back(HatedPlayer{"far_" + std::to_string(i), sink.boss.x + 6000.0, sink.boss.y, sink.boss.z, false});
    }

    const auto t0 = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::FlameBarrage, t0, dragon);
    // Nothing fires before notify at 3.0333s.
    step_to(svc, sink, dragon, t0 + dur_s(3.0));
    assert(sink.player_hits.empty());

    // Advance past 3.0333s + 15 * 0.2s stagger.
    step_to(svc, sink, dragon, t0 + dur_s(6.5));
    // 50 in range -> trunc(50*0.3) = 15 targets; all 15 unbombed players must be prioritized over bombed players.
    assert(sink.player_hits.size() == 15);
    std::set<std::string> hit_keys;
    for (size_t i = 0; i < sink.player_hits.size(); ++i) {
        assert(sink.player_hits[i].ability_id == 0x5429e6339ff60082ULL);
        assert(sink.player_hits[i].hit_id == 0x5429e650cf40054aULL);
        assert(sink.player_hits[i].key.rfind("fresh_", 0) == 0);
        hit_keys.insert(sink.player_hits[i].key);
        if (i > 0) {
            const double gap = std::chrono::duration<double>(sink.player_hits[i].at - sink.player_hits[i - 1].at).count();
            assert(gap >= 0.14);   // 0.2s stagger stepped at 0.05s
        }
    }
    assert(hit_keys.size() == 15);
    std::cout << "  [ok] FlameBarrage notify 3.0333s, 5500 cm filter, unbombed priority, 0.2s stagger -> 0x5429e650cf40054a\n";
}

void test_minion_summon_unlinked_patches_only() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 7u);
    DragonState dragon;
    const uint64_t p1 = sink.add_flame_patch(sink.boss.x + 1200.0, sink.boss.y, sink.boss.z);
    const uint64_t p2 = sink.add_flame_patch(sink.boss.x - 4400.0, sink.boss.y, sink.boss.z);
    const uint64_t p_far = sink.add_flame_patch(sink.boss.x + 4700.0, sink.boss.y, sink.boss.z);

    const auto t0 = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::MinionSummon, t0, dragon);
    step_to(svc, sink, dragon, t0 + dur_s(1.4));
    assert(sink.minions.empty());

    step_to(svc, sink, dragon, t0 + dur_s(1.5));
    assert(sink.minions.size() == 2);
    assert(sink.zones.at(p1).paused && sink.zones.at(p2).paused && !sink.zones.at(p_far).paused);
    for (const auto& [actor, m] : sink.minions) {
        assert(m.level == 27 && m.elite_rank == 2);
        assert(m.class_path == svc.config().flame_minion_class);
        assert(svc.is_owned_minion(actor) && svc.owner_of_minion(actor) == std::optional<uint64_t>{kBoss});
    }

    // Second MinionSummon does NOT duplicate minions onto already-linked living patches.
    svc.on_ability_started(kBoss, FirebrandRole::MinionSummon, sink.now, dragon);
    step_to(svc, sink, dragon, sink.now + dur_s(1.6));
    assert(sink.minions.size() == 2);
    std::cout << "  [ok] MinionSummon notify 1.4178s, 4500 cm unlinked patches -> lv27 FlameMinion + paused patch\n";
}

void test_rain_of_fire_waves_drops_and_tail_summon() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 19u);
    DragonState dragon;
    // Place one pre-existing unlinked FlamePatch at +2000 cm (denies 950 cm around it AND gets summoned at 13.7952s!).
    const uint64_t existing = sink.add_flame_patch(sink.boss.x + 2000.0, sink.boss.y, sink.boss.z);

    const auto t0 = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::RainOfFire, t0, dragon);
    assert(dragon.in_flight && sink.invulnerable && sink.not_targetable);

    // Before 1.9282s: no drops yet.
    step_to(svc, sink, dragon, t0 + dur_s(1.9));
    size_t drops = 0;
    for (const auto& [_, z] : sink.zones) if (z.record_id == 0x5429e65866100001ULL) ++drops;
    assert(drops == 0);

    // After wave 0 (1.9282s) + 1.0s: wave 0 and wave 1 spawned; after all 8 waves (8.9282s) + 2.5s expiry = 11.4282s,
    // every FireBallDrop has spawned a paused FlamePatch + linked FlameMinion, while `existing` is still unpaused.
    step_to(svc, sink, dragon, t0 + dur_s(12.0));
    std::vector<FakeZone> drop_list;
    for (const auto& [h, z] : sink.zones) {
        if (z.record_id == 0x5429e65866100001ULL) {
            assert(z.source_ability_id == 0x5429e659a6d50001ULL);
            drop_list.push_back(z);
        } else if (h != existing && z.record_id == sink.flame_patch_record_id) {
            assert(z.source_ability_id == 0x5429e659a6d50001ULL);
        }
    }
    assert(!drop_list.empty() && drop_list.size() <= 24);
    // Verify ring bounds [750, 4050] cm, 950 cm denial from existing patch, and pairwise 950 cm separation.
    for (size_t i = 0; i < drop_list.size(); ++i) {
        const double dist = std::hypot(drop_list[i].x - sink.boss.x, drop_list[i].y - sink.boss.y);
        assert(dist >= 750.0 - 1e-6 && dist <= 4050.0 + 1e-6);
        const double d_existing = std::hypot(drop_list[i].x - sink.zones.at(existing).x,
                                             drop_list[i].y - sink.zones.at(existing).y);
        assert(d_existing >= 950.0 - 1e-6);
        for (size_t j = i + 1; j < drop_list.size(); ++j) {
            const double pair = std::hypot(drop_list[i].x - drop_list[j].x, drop_list[i].y - drop_list[j].y);
            assert(pair >= 950.0 - 1e-6);
        }
    }
    const size_t minions_before_tail = sink.minions.size();
    assert(minions_before_tail == drop_list.size());
    assert(!sink.zones.at(existing).paused);

    // At 13.7952s tail FlamePillarSummon spawns a FlameMinion on `existing` and pauses it, without duplicating drop minions.
    step_to(svc, sink, dragon, t0 + dur_s(14.0));
    assert(sink.minions.size() == minions_before_tail + 1);
    assert(sink.zones.at(existing).paused);
    std::cout << "  [ok] RainofFire 225 cm grid [750,4050] cm, 950 cm denial, " << drop_list.size()
              << " FireBallDrops -> paused FlamePatches + FlameMinions + 13.7952s FlamePillarSummon\n";
}

void test_flame_absorption_and_minion_death() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 11u);
    DragonState dragon;
    const uint64_t p1 = sink.add_flame_patch(sink.boss.x + 1000.0, sink.boss.y, sink.boss.z);
    const uint64_t p2 = sink.add_flame_patch(sink.boss.x - 1500.0, sink.boss.y, sink.boss.z);
    const uint64_t p3 = sink.add_flame_patch(sink.boss.x + 2000.0, sink.boss.y, sink.boss.z);

    svc.on_ability_started(kBoss, FirebrandRole::MinionSummon, sink.now, dragon);
    step_to(svc, sink, dragon, sink.now + dur_s(1.6));
    assert(sink.minions.size() == 3);
    std::vector<uint64_t> ids;
    for (const auto& [actor, _] : sink.minions) ids.push_back(actor);

    const auto t_abs = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::FlameAbsorption, t_abs, dragon);
    // 1.25s mark: all 3 minions within 5000 cm receive 0x5429e66b134a1460.
    step_to(svc, sink, dragon, t_abs + dur_s(1.3));
    size_t marks = 0;
    for (const auto& h : sink.npc_hits) {
        if (h.hit_id == 0x5429e66b134a1460ULL) {
            assert(h.ability_id == 0x5429e63cd79e0001ULL);
            ++marks;
        }
    }
    assert(marks == 3);

    // Players kill minion 0 before 15.625s: its linked patch fades immediately, and it grants NO Enrage stack.
    const auto killed_patch = svc.patch_of_minion(ids[0]);
    assert(killed_patch.has_value());
    sink.minions.at(ids[0]).alive = false;
    svc.on_minion_died(ids[0]);
    assert(sink.zones.at(*killed_patch).faded);
    assert(svc.live_minion_count(kBoss) == 2);

    // At 15.625s: remaining 2 living minions fade their patches, die via 0x5429e66b0059015f, and grant +2 Enrage_Buff.
    step_to(svc, sink, dragon, t_abs + dur_s(15.7));
    size_t absorbed_kills = 0, enrage_stacks = 0;
    for (const auto& h : sink.npc_hits) {
        if (h.hit_id == 0x5429e66b0059015fULL) {
            assert(h.ability_id == 0x5429e63cd79e0001ULL);
            ++absorbed_kills;
        }
        if (h.hit_id == 0x5429e66b011b0160ULL && h.target == kBoss) {
            assert(h.ability_id == 0x5429e63cd79e0001ULL);
            ++enrage_stacks;
        }
    }
    assert(absorbed_kills == 2 && enrage_stacks == 2);
    assert(sink.zones.at(p1).faded && sink.zones.at(p2).faded && sink.zones.at(p3).faded);
    assert(svc.live_minion_count(kBoss) == 0);
    std::cout << "  [ok] FlameAbsorption 1.25s mark -> minion death fades patch -> 15.625s absorbs survivors (+1 Enrage each)\n";
}

void test_flight_sweep_and_return_to_takeoff() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 3u);
    DragonState dragon;
    sink.boss = BossTransform{1000.0, 2000.0, 300.0, 0.0, true};
    sink.hated = {HatedPlayer{"tank", 6000.0, 2000.0, 300.0, false}};

    const auto t0 = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::AirBreath, t0, dragon, "tank");
    assert(dragon.in_flight && dragon.has_takeoff);
    assert(dragon.takeoff_x == 1000.0 && dragon.takeoff_y == 2000.0 && dragon.takeoff_z == 300.0);
    assert(sink.invulnerable && sink.not_targetable);
    assert(sink.move_log.size() == 1 && !sink.move_log.front().moving && sink.move_log.front().airborne);

    // Before 2.2333s: still at takeoff.
    step_to(svc, sink, dragon, t0 + dur_s(2.1));
    assert(sink.boss.x == 1000.0);

    // Through 4.0s (clamped to Release start): sweeps 3180.06 cm forward along +X toward tank while airborne.
    const double expected_sweep = 1800.0 * (4.0 - 2.2333);
    step_to(svc, sink, dragon, t0 + dur_s(4.1));
    assert(std::abs(sink.boss.x - (1000.0 + expected_sweep)) < 1e-2 && std::abs(sink.boss.y - 2000.0) < 1e-3);
    assert(!svc.is_air_sweeping(kBoss));
    assert(sink.move_log.back().airborne && !sink.move_log.back().moving);
    assert(dragon.in_flight && sink.invulnerable && sink.not_targetable);

    // At 5.6108s Release touchdown: restores ground movement mode (airborne=false).
    step_to(svc, sink, dragon, t0 + dur_s(5.7));
    assert(!sink.move_log.back().airborne && !sink.move_log.back().moving);

    // At 8.0s swing end (`on_ability_ended`): clears in_flight & targetability while preserving takeoff coordinates.
    svc.on_ability_ended(kBoss, FirebrandRole::AirBreath, dragon);
    assert(!dragon.in_flight && dragon.has_takeoff);
    assert(dragon.takeoff_x == 1000.0 && dragon.takeoff_y == 2000.0 && dragon.takeoff_z == 300.0);
    assert(!sink.invulnerable && !sink.not_targetable);
    assert(!sink.move_log.back().airborne);

    // A second AirBreath in the same gambit preserves the original takeoff spot rather than overwriting it.
    const double mid_x = sink.boss.x;
    svc.on_ability_started(kBoss, FirebrandRole::AirBreath, sink.now, dragon, "tank");
    assert(dragon.in_flight && dragon.takeoff_x == 1000.0 && mid_x > 4000.0);
    svc.on_ability_ended(kBoss, FirebrandRole::AirBreath, dragon);
    assert(!dragon.in_flight && !sink.invulnerable && !sink.not_targetable);

    // AirEnd signals return_to_takeoff_owed -> next tick starts a ground walk (#146) instead of teleporting.
    const double landed_x = sink.boss.x;
    dragon.return_to_takeoff_owed = true;
    step_to(svc, sink, dragon, sink.now + dur_s(0.1));
    assert(!dragon.in_flight && !dragon.has_takeoff && !dragon.return_to_takeoff_owed);
    assert(!sink.invulnerable && !sink.not_targetable);
    assert(sink.boss.x == landed_x);   // did NOT teleport back
    assert(sink.walk_log.size() == 1);
    assert(sink.walk_log.front().boss == kBoss && sink.walk_log.front().x == 1000.0 &&
           sink.walk_log.front().y == 2000.0 && sink.walk_log.front().z == 300.0 &&
           sink.walk_log.front().arrival_cm == 50.0);
    std::cout << "  [ok] Flight mode 13->10, 4.0s sweep clamp, 5.61s landing, on_ability_ended, ground walk to takeoff\n";
}

void test_air_sweep_throttle_and_velocity() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 13u);
    DragonState dragon;
    sink.boss = BossTransform{1000.0, 2000.0, 300.0, 0.0, true};
    sink.hated = {HatedPlayer{"tank", 6000.0, 2000.0, 300.0, false}};

    const auto t0 = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::AirBreath, t0, dragon, "tank");
    assert(sink.move_log.size() == 1 && !sink.move_log.front().moving && sink.move_log.front().airborne);
    sink.move_log.clear();

    // Step directly to exact travel start (`dt == 0`) first, then tick at 16 ms combat-loop cadence through sweep end.
    sink.now = t0 + dur_s(svc.config().air_breath_travel_start_s);
    svc.tick(kBoss, sink.now, dragon);
    assert(sink.move_log.size() == 1);
    assert(sink.move_log.front().moving && sink.move_log.front().airborne);
    assert(std::abs(sink.move_log.front().vx - 1800.0) < 1e-6);
    assert(std::abs(sink.move_log.front().vy) < 1e-6 && std::abs(sink.move_log.front().vz) < 1e-6);

    step_to(svc, sink, dragon, t0 + dur_s(4.1), /*step_s=*/0.016);
    // 1.7667 s sweep (2.2333..4.0 s) at 62.5 ms phase-locked cadence over 16 ms ticks yields ~29 moving + 1 stop.
    assert(sink.move_log.size() >= 25 && sink.move_log.size() <= 35);
    for (size_t i = 0; i + 1 < sink.move_log.size(); ++i) {
        assert(sink.move_log[i].moving && sink.move_log[i].airborne);
        assert(std::abs(sink.move_log[i].vx - 1800.0) < 1e-6);
        assert(std::abs(sink.move_log[i].vy) < 1e-6 && std::abs(sink.move_log[i].vz) < 1e-6);
        if (i > 0) {
            const double gap_s = std::chrono::duration<double>(sink.move_log[i].at - sink.move_log[i - 1].at).count();
            assert(gap_s >= 0.045);   // phase-locked 62.5 ms over 16 ms ticks steps in 48 ms / 64 ms jumps
        }
    }
    const size_t moving_count = sink.move_log.size() - 1;
    const double moving_span_s =
        std::chrono::duration<double>(sink.move_log[moving_count - 1].at - sink.move_log.front().at).count();
    const double avg_period_s = moving_span_s / static_cast<double>(moving_count - 1);
    assert(avg_period_s >= 0.060 && avg_period_s <= 0.066);
    const auto& stop = sink.move_log.back();
    assert(!stop.moving && stop.airborne);
    assert(stop.vx == 0.0 && stop.vy == 0.0 && stop.vz == 0.0);
    const double expected_x = 1000.0 + 1800.0 * (4.0 - 2.2333);
    assert(std::abs(stop.x - expected_x) < 1e-2 && std::abs(stop.y - 2000.0) < 1e-3);
    std::cout << "  [ok] AirMobileStraightBreath 62.5 ms throttle (" << sink.move_log.size()
              << " moves), tick-0 velocity 1800 cm/s, exact 4.0s stop\n";
}

void test_rain_of_fire_end_and_absorption_abort_cleanup() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 23u);
    DragonState dragon;
    sink.add_flame_patch(sink.boss.x + 1000.0, sink.boss.y, sink.boss.z);

    // RainofFire sets airborne/untargetable; on_ability_ended restores ground mode & targetability while keeping takeoff.
    svc.on_ability_started(kBoss, FirebrandRole::RainOfFire, sink.now, dragon);
    assert(dragon.in_flight && dragon.has_takeoff && sink.invulnerable && sink.not_targetable);
    assert(sink.move_log.back().airborne);
    svc.on_ability_ended(kBoss, FirebrandRole::RainOfFire, dragon);
    assert(!dragon.in_flight && dragon.has_takeoff && !sink.invulnerable && !sink.not_targetable);
    assert(!sink.move_log.back().airborne);

    // Summon minion, start FlameAbsorption, mark at 1.25s, then abort early before 15.625s.
    svc.on_ability_started(kBoss, FirebrandRole::MinionSummon, sink.now, dragon);
    step_to(svc, sink, dragon, sink.now + dur_s(1.6));
    assert(sink.minions.size() == 1);
    const uint64_t minion = sink.minions.begin()->first;

    const auto t_abs = sink.now;
    svc.on_ability_started(kBoss, FirebrandRole::FlameAbsorption, t_abs, dragon);
    step_to(svc, sink, dragon, t_abs + dur_s(1.3));
    svc.on_ability_ended(kBoss, FirebrandRole::FlameAbsorption, dragon);
    assert(sink.cleared_effects.size() == 1);
    assert(sink.cleared_effects.front().boss == kBoss && sink.cleared_effects.front().target == minion &&
           sink.cleared_effects.front().effect_id == 0x5429e66b10e51382ULL);

    // Pending 15.625s absorption timer was canceled: minion survives with zero Enrage granted.
    const size_t hits_after_abort = sink.npc_hits.size();
    step_to(svc, sink, dragon, t_abs + dur_s(16.0));
    assert(sink.npc_hits.size() == hits_after_abort && sink.minions.at(minion).alive);
    std::cout << "  [ok] RainofFire end restores mode/targetability; FlameAbsorption abort clears UnderAbsorption beam\n";
}

void test_boss_reset_kills_minions_and_fades_all_zones() {
    FakeFirebrandSink sink;
    FirebrandEncounterService svc(sink, FirebrandEncounterConfig{}, 5u);
    DragonState dragon;
    const uint64_t p1 = sink.add_flame_patch(sink.boss.x + 900.0, sink.boss.y, sink.boss.z);
    const uint64_t p_unlinked = sink.add_flame_patch(sink.boss.x + 5000.0, sink.boss.y, sink.boss.z);

    svc.on_ability_started(kBoss, FirebrandRole::MinionSummon, sink.now, dragon);
    step_to(svc, sink, dragon, sink.now + dur_s(1.6));
    assert(svc.live_minion_count(kBoss) == 1);

    // Start RainofFire while airborne so there are pending waves + active FireBallDrops + flight invuln.
    svc.on_ability_started(kBoss, FirebrandRole::AirBreath, sink.now, dragon);
    assert(svc.is_air_sweeping(kBoss));
    svc.on_ability_started(kBoss, FirebrandRole::RainOfFire, sink.now, dragon);
    step_to(svc, sink, dragon, sink.now + dur_s(2.1));
    assert(dragon.in_flight && sink.invulnerable && sink.not_targetable);

    svc.on_boss_reset(kBoss, &dragon);
    assert(!svc.is_air_sweeping(kBoss));
    assert(!dragon.in_flight && !dragon.has_takeoff && !dragon.return_to_takeoff_owed);
    assert(!sink.invulnerable && !sink.not_targetable);
    assert(!sink.move_log.empty() && !sink.move_log.back().airborne);
    assert(!svc.has_encounter(kBoss) && svc.live_minion_count(kBoss) == 0);
    size_t kill_hits = 0;
    for (const auto& h : sink.npc_hits) if (h.hit_id == 0x5429e8c83a1600ffULL) ++kill_hits;
    assert(kill_hits == 1);
    assert(sink.zones.at(p1).faded && sink.zones.at(p_unlinked).faded);
    for (const auto& [_, z] : sink.zones) assert(z.faded);

    // Advancing clock after reset spawns zero zombie minions or drops.
    const size_t zones_before = sink.zones.size();
    const size_t minions_before = sink.minions.size();
    step_to(svc, sink, dragon, sink.now + dur_s(20.0));
    assert(sink.zones.size() == zones_before && sink.minions.size() == minions_before);
    std::cout << "  [ok] Boss death/leash kills minions (0x5429e8c83a1600ff), fades all zones, clears targetability & timers\n";
}

}  // namespace

int main() {
    test_barrage_target_count_formula();
    test_flame_barrage_stagger_and_range();
    test_minion_summon_unlinked_patches_only();
    test_rain_of_fire_waves_drops_and_tail_summon();
    test_flame_absorption_and_minion_death();
    test_flight_sweep_and_return_to_takeoff();
    test_air_sweep_throttle_and_velocity();
    test_rain_of_fire_end_and_absorption_abort_cleanup();
    test_boss_reset_kills_minions_and_fades_all_zones();
    std::cout << "test_firebrand_encounter: all passed\n";
    return 0;
}
