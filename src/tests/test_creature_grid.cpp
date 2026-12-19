// NpcCombatWorld's grid (`nearby`, docs/monster-ai-cost-results.md "Area hits"):
//  - every creature a radius, an ability's box, sphere or cone takes in is among `nearby`'s, in actor order, through
//    moves, removals, replacements and new creatures;
//  - `reindex` finds a creature moved without `moved`, and files it where it stands.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "abilities/targeting_catalog.h"
#include "world/npc_combat.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using aoc::abilities::AbilityReach;
using aoc::world::NpcCombatWorld;

namespace {

std::vector<uint64_t> near_ids(const NpcCombatWorld& world, double x, double y, double reach, double body_scale) {
    std::vector<uint64_t> ids;
    for (const auto& [actor, npc] : world.nearby(x, y, reach, body_scale)) {
        assert(npc.actor_guid == actor);
        ids.push_back(actor);
    }
    assert(std::is_sorted(ids.begin(), ids.end()));
    assert(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
    return ids;
}

bool has(const std::vector<uint64_t>& ids, uint64_t actor) {
    return std::binary_search(ids.begin(), ids.end(), actor);
}

AbilityReach box(float ox, float oy, float ex, float ey) {
    AbilityReach shape;
    shape.has_volume = true;
    shape.shape = 1;
    shape.offset_x = ox, shape.offset_y = oy, shape.extent_x = ex, shape.extent_y = ey;
    return shape;
}

AbilityReach sphere(float ox, float oy, float radius) {
    AbilityReach shape;
    shape.has_volume = true;
    shape.shape = 2;
    shape.offset_x = ox, shape.offset_y = oy, shape.radius = radius;
    return shape;
}

AbilityReach cone(float ox, float angle, float min_reach, float max_reach) {
    AbilityReach shape;
    shape.has_volume = true;
    shape.shape = 4;
    shape.offset_x = ox, shape.angle = angle, shape.min_reach = min_reach, shape.max_reach = max_reach;
    return shape;
}

}  // namespace

int main() {
    std::mt19937_64 rng(20261017);
    std::uniform_real_distribution<double> near_spot(-20000.0, 20000.0), far_spot(-3.0e6, 3.0e6);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    NpcCombatWorld world;
    uint64_t next = 0x1000;
    const auto spawn = [&]() {
        aoc::world::NpcPlacement placement;
        placement.id = "creature-" + std::to_string(next);
        placement.archetype = "Goblin_Gravehide";
        placement.health = 100;
        placement.x_cm = unit(rng) < 0.9 ? near_spot(rng) : far_spot(rng);
        placement.y_cm = unit(rng) < 0.9 ? near_spot(rng) : far_spot(rng);
        placement.body_radius_cm = unit(rng) < 0.05 ? 400.0 : 30.0 + 60.0 * unit(rng);
        world.add(placement, next++);
    };
    for (int i = 0; i < 3000; ++i) spawn();

    const std::vector<std::vector<AbilityReach>> abilities = {
        {box(290, 0, 150, 50)},                       // WeaponCombo_Melee_2H_Spear's box, 290 cm ahead
        {box(0, 0, 250, 250)},                        // the generic combo box
        {sphere(0, 0, 750)},                          // Stomp around the pet
        {sphere(400, -200, 300), box(-100, 0, 80, 300)},
        {cone(-500, 45, 500, 2000)},                  // Mage_ConeOfCold
        {cone(-250, 30, 0, 2500)},                    // Scatter Shot's gather cone
    };

    size_t checked = 0, taken_in = 0;
    for (int round = 0; round < 400; ++round) {
        // The world changes between questions: walks, a teleport, deaths of the record, new creatures.
        std::vector<uint64_t> actors;
        for (const auto& [actor, npc] : world.all()) actors.push_back(actor);
        for (int k = 0; k < 40; ++k) {
            auto* npc = world.mutable_find(actors[rng() % actors.size()]);
            if (unit(rng) < 0.8) npc->x += 600.0 * (unit(rng) - 0.5), npc->y += 600.0 * (unit(rng) - 0.5);
            else npc->x = near_spot(rng), npc->y = near_spot(rng);
            world.moved(npc->actor_guid);
        }
        for (int k = 0; k < 3; ++k) world.forget(actors[rng() % actors.size()]);
        if (round % 7 == 0) {
            aoc::world::NpcPlacement again;
            again.id = "rerolled";
            again.health = 50;
            again.x_cm = near_spot(rng), again.y_cm = near_spot(rng);
            again.body_radius_cm = 45;
            world.replace(again, actors[rng() % actors.size()]);
        }
        for (int k = 0; k < 3; ++k) spawn();

        // A radius, by the same reading the projectile and the zones use: centre within reach + body x scale.
        for (int q = 0; q < 10; ++q) {
            const double x = near_spot(rng), y = near_spot(rng), reach = 6000.0 * unit(rng);
            const double scale = q % 3 == 0 ? 0.0 : q % 3 == 1 ? 1.0 : 1.3;
            const auto ids = near_ids(world, x, y, reach, scale);
            for (const auto& [actor, npc] : world.all()) {
                ++checked;
                if (std::hypot(npc.x - x, npc.y - y) > reach + npc.body_radius_cm * scale) continue;
                ++taken_in;
                assert(has(ids, actor));
            }
        }
        // An ability's own shapes, read by `contains` with the body as slack, facing any way.
        for (const auto& shapes : abilities) {
            const double x = near_spot(rng), y = near_spot(rng), yaw = 360.0 * unit(rng);
            const double reach_scale = unit(rng) < 0.5 ? 1.0 : 1.25, body_scale = unit(rng) < 0.5 ? 1.0 : 1.5;
            const bool from_caster = unit(rng) < 0.3;
            const auto ids = near_ids(world, x, y, aoc::abilities::bound_of(shapes, reach_scale), body_scale);
            for (const auto& [actor, npc] : world.all()) {
                ++checked;
                const bool inside = std::any_of(shapes.begin(), shapes.end(), [&](const AbilityReach& shape) {
                    return shape.contains(npc.x - x, npc.y - y, yaw, npc.body_radius_cm * body_scale,
                                          reach_scale, true, from_caster);
                });
                if (!inside) continue;
                ++taken_in;
                assert(has(ids, actor));
            }
        }
    }
    assert(taken_in > 1000);   // the shapes did take creatures in: the check above was not vacuous

    // A reach too wide (or no number) for the grid: the whole world, in order.
    assert(near_ids(world, 0, 0, 1.0e9, 1.0).size() == world.size());
    assert(near_ids(world, 0, 0, std::nan(""), 1.0).size() == world.size());

    {   // `reach_with_body`, where the grid and the server's hostile players stop: a body at a box's corner, which the
        // box takes in widened by it along both axes, stands past the box's bound plus the body, and inside this.
        const auto shape = box(0, 0, 250, 250);
        for (const double scale : {1.0, 1.5}) {
            const double radius = 60.0, body = radius * scale;
            const double x = 250.0 + 0.75 * body, y = 250.0 + 0.75 * body;
            assert(shape.contains(x, y, 0.0, body));
            assert(std::hypot(x, y) > shape.bound() + body);
            assert(std::hypot(x, y) <= aoc::world::reach_with_body(shape.bound(), radius, scale));
        }
    }

    {   // a writer that forgot `moved`: `nearby` misses it until `reindex` files it again
        uint64_t first = 0;
        const auto none = [](uint64_t, const aoc::world::NpcCombatant&) {};
        assert(world.reindex(first, none) == 0 && first == 0);
        auto* npc = world.mutable_find(world.all().begin()->first);
        npc->x = 2.9e6, npc->y = -2.9e6;   // far from every creature
        assert(!has(near_ids(world, 2.9e6, -2.9e6, 100, 1.0), npc->actor_guid));
        assert(world.reindex(first, none) == 1 && first == npc->actor_guid);
        assert(has(near_ids(world, 2.9e6, -2.9e6, 100, 1.0), npc->actor_guid));
        assert(world.reindex(first, none) == 0);

        // `reindex_slice` visits every combatant across slices of bounded size, wraps cleanly, and detects strays.
        auto* tail_npc = world.mutable_find(world.all().rbegin()->first);
        tail_npc->x = -2.9e6, tail_npc->y = 2.9e6;
        uint64_t cursor = 0;
        size_t visited = 0, strays = 0;
        uint64_t stray_id = 0;
        for (int rounds = 0; rounds < 1000; ++rounds) {
            uint64_t f = 0;
            const size_t s = world.reindex_slice(cursor, 5, f, [&](uint64_t, const aoc::world::NpcCombatant&) { ++visited; });
            if (s) { strays += s; stray_id = f; }
            if (cursor == 0) break;
        }
        assert(visited == world.size());
        assert(strays == 1 && stray_id == tail_npc->actor_guid);
        assert(has(near_ids(world, -2.9e6, 2.9e6, 100, 1.0), tail_npc->actor_guid));

        // `take_scan_dirty` captures newly added and bound actors, then drains empty.
        (void)world.take_scan_dirty();
        assert(world.take_scan_dirty().empty());
        aoc::world::NpcPlacement extra;
        extra.id = "scan-dirty-extra";
        extra.health = 100;
        const uint64_t extra_actor = 0xfeedfaceULL;
        world.add(extra, extra_actor);
        const auto dirty_after_add = world.take_scan_dirty();
        assert(dirty_after_add.size() == 1 && dirty_after_add[0] == extra_actor);
        assert(world.take_scan_dirty().empty());
        world.bind(extra_actor, 1, 2, 3, 4, 60, 7, 8, 9);
        const auto dirty_after_bind = world.take_scan_dirty();
        assert(dirty_after_bind.size() == 1 && dirty_after_bind[0] == extra_actor);
        world.forget(extra_actor);
    }

    {   // `drifted`: exactly the creatures farther than kDriftCm from where `add` placed them, through every move,
        // removal and replacement above, and nothing forgotten left in it (monster_population.cpp's open and close
        // passes test the placement of every other creature in its stead)
        size_t away = 0;
        for (const auto& [actor, npc] : world.all()) {
            const double d = std::hypot(npc.x - npc.placed_x, npc.y - npc.placed_y, npc.z - npc.placed_z);
            assert(world.drifted(actor) == (d > NpcCombatWorld::kDriftCm));
            away += world.drifted(actor) ? 1 : 0;
        }
        assert(away > 0 && away == world.drifted().size());
        const uint64_t actor = world.all().rbegin()->first;
        auto* npc = world.mutable_find(actor);
        const double home_x = npc->placed_x, home_y = npc->placed_y, home_z = npc->placed_z;
        npc->x = home_x + 1500, npc->y = home_y, npc->z = home_z;
        world.moved(actor);
        assert(!world.drifted(actor));
        npc->z = home_z + 1500;   // 21.2 m off, counting the height
        world.moved(actor);
        assert(world.drifted(actor));
        npc->x = home_x, npc->z = home_z;
        world.moved(actor);
        assert(!world.drifted(actor));
        npc->x = home_x + 2500;
        world.moved(actor);
        assert(world.drifted(actor));
        aoc::world::NpcPlacement again;
        again.id = npc->id;
        again.health = 100;
        again.x_cm = home_x, again.y_cm = home_y, again.z_cm = home_z;
        world.replace(again, actor);
        assert(!world.drifted(actor));
        world.mutable_find(actor)->x = home_x + 2500;
        world.moved(actor);
        assert(world.drifted(actor));
        world.forget(actor);
        assert(!world.drifted(actor));
    }

    std::cout << "test_creature_grid: " << checked << " creature checks, " << taken_in << " taken in, all found\n";
}
