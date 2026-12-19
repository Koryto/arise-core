// Unit tests for Tumok the Wretched's TreePhase mushroom-eating service (`TumokMushroomService`) and
// Round 2 source-level wiring pins (#2033 TreePlacement cast-end planting + TreeActivation_VFX,
// MushroomGrab preload, Grow_Buff spawn application, animated cone native geometry).
#undef NDEBUG
#include "features/world_bosses/net/tumok_mushroom_service.h"
#include "tests/source_pins.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

using aoc::world_bosses::ITumokMushroomSink;
using aoc::world_bosses::TumokActorSpot;
using aoc::world_bosses::TumokMushroomConfig;
using aoc::world_bosses::TumokMushroomService;
using Clock = TumokMushroomService::Clock;

constexpr uint64_t kTumok = 0x5000;
constexpr uint64_t kMushroomNear = 0x6001;
constexpr uint64_t kMushroomFar = 0x6002;

Clock::time_point at_s(Clock::time_point base, double seconds) {
    return base + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

struct FakeSink final : ITumokMushroomSink {
    struct MoveOrder {
        uint64_t boss = 0;
        uint64_t mushroom = 0;
        double x = 0.0, y = 0.0, z = 0.0;
        double arrival_cm = 0.0;
    };
    struct GrabEvent {
        uint64_t boss = 0;
        uint64_t mushroom = 0;
        uint64_t ability_id = 0;
        double cast_s = 0.0;
        double anim_s = 0.0;
    };

    std::map<uint64_t, TumokActorSpot> spots;
    std::vector<MoveOrder> moves;
    std::vector<GrabEvent> announces;
    std::vector<std::pair<uint64_t, bool>> ends;
    std::vector<std::pair<uint64_t, uint64_t>> stomps;
    std::vector<std::pair<uint64_t, double>> heals;
    int stop_walk_calls = 0;
    int face_calls = 0;
    bool announce_ok = true;

    TumokActorSpot actor_spot(uint64_t actor) const override {
        const auto it = spots.find(actor);
        return it == spots.end() ? TumokActorSpot{} : it->second;
    }

    void stop_boss_walk(uint64_t /*boss_actor*/) override { ++stop_walk_calls; }

    void move_boss_toward(uint64_t boss_actor, uint64_t mushroom_actor,
                          double x, double y, double z, double arrival_cm) override {
        moves.push_back({boss_actor, mushroom_actor, x, y, z, arrival_cm});
    }

    void face_point(uint64_t /*boss_actor*/, double /*x*/, double /*y*/,
                    Clock::time_point /*now*/) override {
        ++face_calls;
    }

    bool announce_grab(uint64_t boss_actor, uint64_t mushroom_actor, double /*x*/, double /*y*/, double /*z*/,
                       const TumokMushroomConfig& config) override {
        announces.push_back({boss_actor, mushroom_actor, config.grab_ability_id,
                             config.cast_duration_s, config.anim_end_s});
        return announce_ok;
    }

    void end_grab(uint64_t boss_actor, bool interrupted, const TumokMushroomConfig& /*config*/) override {
        ends.push_back({boss_actor, interrupted});
    }

    bool stomp_mushroom(uint64_t boss_actor, uint64_t mushroom_actor,
                        const TumokMushroomConfig& /*config*/) override {
        auto it = spots.find(mushroom_actor);
        if (it == spots.end() || !it->second.alive) return false;
        it->second.alive = false;
        stomps.push_back({boss_actor, mushroom_actor});
        return true;
    }

    void heal_boss(uint64_t boss_actor, const TumokMushroomConfig& config) override {
        heals.push_back({boss_actor, config.heal_fraction});
    }
};

void test_maturity_move_grab_stomp_and_heal() {
    FakeSink sink;
    TumokMushroomService svc(sink);
    const auto t0 = Clock::time_point{};

    sink.spots[kTumok] = {0.0, 0.0, 500.0, true};
    sink.spots[kMushroomNear] = {600.0, 0.0, 100.0, true};
    sink.spots[kMushroomFar] = {1500.0, 0.0, 100.0, true};

    svc.on_mushroom_spawned(kTumok, kMushroomNear, t0);
    svc.on_mushroom_spawned(kTumok, kMushroomFar, t0);
    assert(svc.tracked_mushroom_count(kTumok) == 2);
    assert(svc.is_tracked_mushroom(kMushroomNear));

    // Before 20.0 s maturity: Tumok ignores immature mushrooms.
    assert(svc.mature_mushroom_count(kTumok, at_s(t0, 19.9)) == 0);
    assert(!svc.step_tree_phase(kTumok, at_s(t0, 19.9), /*movement_locked=*/false));
    assert(sink.moves.empty() && sink.announces.empty());

    // At 20.0 s maturity while rooted: cannot move yet, yields to normal melee.
    assert(svc.mature_mushroom_count(kTumok, at_s(t0, 20.0)) == 2);
    assert(!svc.step_tree_phase(kTumok, at_s(t0, 20.0), /*movement_locked=*/true));
    assert(sink.moves.empty());

    // Unlocked: guides Tumok toward the nearest mature mushroom (600 cm vs 1500 cm).
    assert(svc.step_tree_phase(kTumok, at_s(t0, 20.0), /*movement_locked=*/false));
    assert(sink.moves.size() == 1);
    assert(sink.moves.front().mushroom == kMushroomNear);
    assert(std::abs(sink.moves.front().arrival_cm - 300.0) < 1e-6);
    assert(sink.announces.empty());

    // Once Tumok walks within 300 cm: stops walk, faces mushroom, announces MushroomGrab (0x5429e62bac580000).
    sink.spots[kTumok] = {350.0, 0.0, 500.0, true};
    const auto cast_t = at_s(t0, 21.0);
    assert(svc.step_tree_phase(kTumok, cast_t, /*movement_locked=*/false));
    assert(svc.has_active_grab(kTumok));
    assert(sink.stop_walk_calls == 1 && sink.face_calls == 1);
    assert(sink.announces.size() == 1);
    assert(sink.announces.front().ability_id == 0x5429e62bac580000ULL);
    assert(sink.announces.front().mushroom == kMushroomNear);
    assert(std::abs(sink.announces.front().cast_s - 1.3245) < 1e-6);
    assert(std::abs(sink.announces.front().anim_s - 2.6547) < 1e-6);

    // Before 0.6687 s: nothing has landed yet.
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 0.65)));
    assert(sink.stomps.empty() && sink.heals.empty() && sink.ends.empty());

    // At 0.6687 s: stomps mushroom (suppressing DeathHeal) and untracks it.
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 0.67)));
    assert(sink.stomps.size() == 1 && sink.stomps.front() == (std::pair<uint64_t, uint64_t>{kTumok, kMushroomNear}));
    assert(!svc.is_tracked_mushroom(kMushroomNear));
    assert(sink.heals.empty());

    // At 1.3317 s: heals Tumok for +20% MaxHealth with VFX confirmation.
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 1.34)));
    assert(sink.heals.size() == 1 && sink.heals.front().first == kTumok);
    assert(std::abs(sink.heals.front().second - 0.20) < 1e-6);
    assert(sink.ends.empty());

    // At 2.6547 s: grab montage finishes cleanly.
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 2.66)));
    assert(sink.ends.size() == 1 && sink.ends.front() == (std::pair<uint64_t, bool>{kTumok, false}));
    assert(!svc.has_active_grab(kTumok));
    assert(!svc.tick_active_grab(kTumok, at_s(cast_t, 2.70)));
}

void test_player_kills_mushroom_before_stomp_denies_heal() {
    FakeSink sink;
    TumokMushroomService svc(sink);
    const auto t0 = Clock::time_point{};

    sink.spots[kTumok] = {0.0, 0.0, 500.0, true};
    sink.spots[kMushroomNear] = {200.0, 0.0, 100.0, true};
    svc.on_mushroom_spawned(kTumok, kMushroomNear, t0);

    const auto cast_t = at_s(t0, 20.5);
    assert(svc.step_tree_phase(kTumok, cast_t, false));
    assert(svc.has_active_grab(kTumok));

    // Players burst the mushroom down at 0.40 s before Tumok's 0.6687 s stomp notify.
    sink.spots[kMushroomNear].alive = false;
    svc.on_mushroom_gone(kMushroomNear);

    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 0.70)));
    assert(sink.stomps.empty());
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 1.40)));
    assert(sink.heals.empty());
    assert(svc.tick_active_grab(kTumok, at_s(cast_t, 2.70)));
    assert(sink.ends.size() == 1 && !sink.ends.front().second);
    assert(!svc.has_active_grab(kTumok));
}

void test_reset_and_tree_phase_end_cleanup() {
    FakeSink sink;
    TumokMushroomService svc(sink);
    const auto t0 = Clock::time_point{};

    sink.spots[kTumok] = {0.0, 0.0, 500.0, true};
    sink.spots[kMushroomNear] = {150.0, 0.0, 100.0, true};
    sink.spots[kMushroomFar] = {900.0, 0.0, 100.0, true};
    svc.on_mushroom_spawned(kTumok, kMushroomNear, t0);
    svc.on_mushroom_spawned(kTumok, kMushroomFar, t0);

    assert(svc.step_tree_phase(kTumok, at_s(t0, 21.0), false));
    assert(svc.has_active_grab(kTumok));

    // Leaving TreePhase interrupts active grab cleanly while preserving tracked living mushrooms.
    svc.on_tree_phase_ended(kTumok);
    assert(!svc.has_active_grab(kTumok));
    assert(sink.ends.size() == 1 && sink.ends.front() == (std::pair<uint64_t, bool>{kTumok, true}));
    assert(svc.tracked_mushroom_count(kTumok) == 2);

    // Leash/death clears all tracked mushrooms for the owner.
    svc.on_owner_reset(kTumok);
    assert(svc.tracked_mushroom_count(kTumok) == 0);
    assert(!svc.is_tracked_mushroom(kMushroomNear) && !svc.is_tracked_mushroom(kMushroomFar));
}

void test_source_wiring_pins() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto adds = without_comments(read_source(root / "src/net/game_server/creature_adds.cpp"));
    const auto geom = without_comments(read_source(root / "src/features/combat/net/game_server_target_geometry.cpp"));

    // Fix 2 (#2033): TreePlacement plants on cast_duration before swing_over, and hold_npc_self_effect shows FX-bearing hidden effects.
    pin(has(attacks, "if ((!rec->hidden() || rec->has_fx()) && !clients_.empty())"),
        "hold_npc_self_effect replicates hidden effects carrying EffectFXId");
    pin(in_order(attacks, "swing.ability == \"CyclopsShaman_TreePlacement\" &&", "if (swing_over)"),
        "TreePlacement plants at cast_duration completion before swing_over");

    // Fix 3: CyclopsShaman_MushroomGrab is preloaded onto CyclopsShaman_C's AbilityComponent.
    pin(has(attacks, "add_name(\"CyclopsShaman_MushroomGrab\")"),
        "monster_ability_records preloads CyclopsShaman_MushroomGrab");

    // Fix 4: CyclopsShaman_TotemTreeMushroom_C applies CyclopsShamanMushroom_Grow_Buff on stand.
    pin(has(adds, "0x5429e3d79f9d0003ULL") && has(adds, "on_mushroom_spawned("),
        "creature_add_stand applies Grow_Buff and registers mushroom with TumokMushroomService");

    // Fix 5: Animated single unrotated cones use native target_shapes_contain_player with standing_height_of.
    pin(has(attacks, "target_shapes_contain_player(active_vols,") &&
            has(attacks, "aoc::world::standing_height_of(npc->monster_definition)"),
        "npc_attacks uses native cone_overlaps for animated cones with caster standing height");
    pin(has(geom, "origin_standing_height_cm"),
        "game_server_target_geometry accepts caller origin_standing_height_cm");
}

}  // namespace

int main() {
    test_maturity_move_grab_stomp_and_heal();
    test_player_kills_mushroom_before_stomp_denies_heal();
    test_reset_and_tree_phase_end_cleanup();
    test_source_wiring_pins();
    std::cout << "test_tumok_mushroom_service: ok\n";
    return 0;
}
