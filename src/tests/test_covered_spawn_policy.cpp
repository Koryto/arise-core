// Unit tests for world/covered_spawn_policy.h (#1935):
// Verifies that SnapToGround placements standing on a structure or terrain floor
// beneath a low roof/canopy (such as stables, stalls, or porches) receive
// bExactLocationSpawn = true so UE5's delayed 2.5-half-height overhead floor snap
// cannot teleport them onto the roof, while open-sky, tall-bridge, and already-exact
// placements are left untouched.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "tests/collision_test_files.h"
#include "world/covered_spawn_policy.h"
#include "world/standing_height.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace aoc::world;
using aoc::test_files::at;
using aoc::test_files::box;
using aoc::test_files::TestMesh;
using aoc::test_files::TestPlacement;
using aoc::test_files::TestTile;
using aoc::test_files::write_collision;
using aoc::test_files::write_flat_terrain;

namespace {

std::shared_ptr<MonsterDefinition> make_def(double standing_height_cm) {
    auto def = std::make_shared<MonsterDefinition>();
    def->standing_height_cm = standing_height_cm;
    return def;
}

NpcPlacement make_placement(const std::string& id, double x, double y, double feet_z,
                            const std::shared_ptr<MonsterDefinition>& def, bool exact = false) {
    NpcPlacement p;
    p.id = id;
    p.spawn_slot = "slot-" + id;
    p.x_cm = x;
    p.y_cm = y;
    p.z_cm = feet_z + standing_height_of(def);
    p.monster_definition = def;
    p.interact_info.exact_location_spawn = exact;
    return p;
}

}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path();
    const auto col_file = dir / "aoc-covered-spawn-policy-col.bin";
    const auto ter_file = dir / "aoc-covered-spawn-policy-ter.bin";
    const uint32_t solid = StructureCollision::kNavRelevant;

    // Geometry on flat terrain (z = 0):
    // 1. Stables at (1000, 1000): packed floor slab (z in [0, 20]), roof slab (z in [320, 360]) -> headroom = 300 cm.
    // 2. Open canopy at (3000, 1000): no floor slab (terrain at z = 0), awning slab (z in [280, 310]) -> headroom = 280 cm.
    // 3. Tall bridge at (5000, 1000): terrain at z = 0, bridge deck (z in [1200, 1300]) -> headroom = 1200 cm.
    // 4. Low cramped slab at (7000, 1000): terrain at z = 0, slab (z in [50, 80]) -> headroom = 50 cm (below min_walkable).
    // 5. Open sky at (9000, 1000): terrain at z = 0, headroom = +inf.
    const std::vector<TestMesh> meshes = {
        box("stable_floor", 50),
        box("stable_roof", 50),
        box("canopy", 50),
        box("bridge", 50),
        box("low_slab", 50),
    };
    const std::vector<TestTile> tiles = {
        {0, 0, {
            {0, solid, at(1000, 1000, 10, 6, 6, 0.2f)},
            {1, solid, at(1000, 1000, 340, 6, 6, 0.4f)},
            {2, solid, at(3000, 1000, 295, 6, 6, 0.3f)},
            {3, solid, at(5000, 1000, 1250, 8, 8, 1.0f)},
            {4, solid, at(7000, 1000, 65, 6, 6, 0.3f)},
        }},
    };
    write_collision(col_file, meshes, tiles);
    write_flat_terrain(ter_file);

    const auto structures = StructureCollision::load(col_file);
    const auto terrain = TerrainHeights::load(ter_file);
    assert(structures.problem().empty() && !structures.empty() && !terrain.empty());

    const WorldGround ground(&terrain, &structures);
    const WorldGround terrain_only(&terrain, nullptr);
    assert(ground.has_structures());
    assert(!terrain_only.has_structures());

    const auto horse = make_def(110.0);    // threshold = max(400, 3.5*110 + 50) = 435 cm
    const auto villager = make_def(98.0);  // threshold = max(400, 3.5*98 + 50) = 400 cm
    assert(CoveredSpawnPolicy::trace_ceiling_threshold_cm(make_placement("h", 0, 0, 0, horse)) == 435.0);
    assert(CoveredSpawnPolicy::trace_ceiling_threshold_cm(make_placement("v", 0, 0, 0, villager)) == 400.0);

    MonsterPopulation pop;
    pop.placements.push_back(make_placement("stable-horse", 1000, 1000, 20.0, horse));
    pop.placements.push_back(make_placement("canopy-villager", 3000, 1000, 0.0, villager));
    pop.placements.push_back(make_placement("bridge-villager", 5000, 1000, 0.0, villager));
    pop.placements.push_back(make_placement("cramped-mob", 7000, 1000, 0.0, villager));
    pop.placements.push_back(make_placement("open-sky-horse", 9000, 1000, 0.0, horse));
    pop.placements.push_back(make_placement("already-exact", 1000, 1000, 20.0, horse, true));
    pop.alternatives["slot-stable-horse"].push_back({make_placement("stable-horse-alt", 1000, 1000, 20.0, horse), 50.0});
    pop.alternatives["slot-open-sky-horse"].push_back({make_placement("open-sky-alt", 9000, 1000, 0.0, horse), 50.0});

    // Without structures, nothing is flagged.
    const auto noop = CoveredSpawnPolicy::apply(pop, terrain_only);
    assert(noop.flagged_placements == 0 && noop.flagged_alternatives == 0);

    // With structures, only the covered walkable placements (stables + canopy) and covered alternative are flagged.
    const auto res = CoveredSpawnPolicy::apply(pop, ground);
    assert(res.flagged_placements == 2);
    assert(res.flagged_alternatives == 1);

    assert(pop.placements[0].interact_info.exact_location_spawn == true);   // stable-horse
    assert(pop.placements[1].interact_info.exact_location_spawn == true);   // canopy-villager
    assert(pop.placements[2].interact_info.exact_location_spawn == false);  // bridge-villager (12 m headroom)
    assert(pop.placements[3].interact_info.exact_location_spawn == false);  // cramped-mob (50 cm headroom)
    assert(pop.placements[4].interact_info.exact_location_spawn == false);  // open-sky-horse (+inf headroom)
    assert(pop.placements[5].interact_info.exact_location_spawn == true);   // already-exact (not double-counted)
    assert(pop.alternatives["slot-stable-horse"][0].placement.interact_info.exact_location_spawn == true);
    assert(pop.alternatives["slot-open-sky-horse"][0].placement.interact_info.exact_location_spawn == false);

    // Idempotent second pass flags nothing new.
    const auto second = CoveredSpawnPolicy::apply(pop, ground);
    assert(second.flagged_placements == 0 && second.flagged_alternatives == 0);

    std::error_code ec;
    std::filesystem::remove(col_file, ec);
    std::filesystem::remove(ter_file, ec);
    std::printf("test_covered_spawn_policy: PASS\n");
    return 0;
}
