// Edge cases, boundary values, and missing/malformed row handling for projectile path catalog and contact geometry.
#include "abilities/projectile_path_catalog.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::abilities::Contact;
using aoc::abilities::first_contact;
using aoc::abilities::ProjectilePath;
using aoc::abilities::ProjectilePathCatalog;

int main() {
    // ---- 1. ProjectilePath default member initializers -----------------------
    // Shows default member values on a freshly constructed ProjectilePath.
    {
        const ProjectilePath p;
        assert(p.key == 0);
        assert(p.record == 0);
        assert(p.at == 0.0);
        assert(p.speed == 0.0);
        assert(p.range == 0.0);
        assert(p.lifetime == 0.0);
        assert(p.radius == 0.0);
        assert(p.angular_speed == 0.0);
        assert(p.trajectory == 0);
        assert(!p.hits_non_targets);
        assert(p.hit_interval == 0.0);
    }

    // ---- 2. ProjectilePath::hits_over non-positive intervals and seconds ----
    // Shows hits_over returns 1 when hit_interval <= 0 or seconds <= 0, including negatives.
    {
        ProjectilePath p;
        p.hit_interval = 0.0;
        assert(p.hits_over(10.0) == 1);
        p.hit_interval = -0.5;
        assert(p.hits_over(5.0) == 1);
        p.hit_interval = 0.5;
        assert(p.hits_over(0.0) == 1);
        assert(p.hits_over(-2.0) == 1);
        p.hit_interval = -1.0;
        assert(p.hits_over(-1.0) == 1);
    }

    // ---- 3. ProjectilePath::hits_over positive intervals and division edges -
    // Shows hits_over computes 1 + static_cast<int>(seconds / hit_interval) at sub-interval and multiple boundaries.
    {
        ProjectilePath p;
        p.hit_interval = 0.5;
        assert(p.hits_over(0.25) == 1);
        assert(p.hits_over(0.499) == 1);
        assert(p.hits_over(0.5) == 2);
        assert(p.hits_over(0.501) == 2);
        assert(p.hits_over(0.999) == 2);
        assert(p.hits_over(1.0) == 3);
        assert(p.hits_over(2.5) == 6);

        p.hit_interval = 0.25;
        assert(p.hits_over(0.24) == 1);
        assert(p.hits_over(0.25) == 2);
        assert(p.hits_over(1.0) == 5);
    }

    // ---- 4. ProjectilePath::straight trajectory and angular speed limits ----
    // Shows straight requires trajectory == 0 and angular_speed <= 0, refusing non-zero trajectories or steering.
    {
        ProjectilePath p;
        p.trajectory = 0; p.angular_speed = 0.0;
        assert(p.straight());
        p.trajectory = 0; p.angular_speed = -0.5;
        assert(p.straight());
        p.trajectory = 0; p.angular_speed = 0.001;
        assert(!p.straight());
        p.trajectory = 0; p.angular_speed = 10.0;
        assert(!p.straight());
        p.trajectory = 2; p.angular_speed = 0.0;
        assert(!p.straight());
        p.trajectory = 2; p.angular_speed = -5.0;
        assert(!p.straight());
        p.trajectory = 1; p.angular_speed = 0.0;
        assert(!p.straight());
        p.trajectory = -1; p.angular_speed = 0.0;
        assert(!p.straight());
    }

    // ---- 4b. ProjectilePath::trajectory_of, homing, non_homing, non_homing_hits ----
    {
        assert(ProjectilePath::trajectory_of("PROJECTILE_Straight") == 0);
        assert(ProjectilePath::trajectory_of("PROJECTILE_StraightToTarget") == 1);
        assert(ProjectilePath::trajectory_of("PROJECTILE_Homing") == 2);
        assert(ProjectilePath::trajectory_of("PROJECTILE_Arcing") == 3);
        assert(ProjectilePath::trajectory_of("PROJECTILE_HomingArcing") == 4);
        assert(ProjectilePath::trajectory_of("") == -1);
        assert(ProjectilePath::trajectory_of("PROJECTILE_Unknown") == -1);

        ProjectilePath p;
        for (int t : {0, 1, 3}) {
            p.trajectory = t;
            assert(!p.homing() && p.non_homing());
        }
        for (int t : {2, 4}) {
            p.trajectory = t;
            assert(p.homing() && !p.non_homing());
        }
        for (int t : {-1, 5}) {
            p.trajectory = t;
            assert(!p.homing() && !p.non_homing());
        }

        // Point-blank (zero-length aim) and NaN coordinates in non_homing_hits.
        p.trajectory = 1;
        p.radius = 20.0;
        p.range = 1000.0;
        assert(aoc::abilities::non_homing_hits(p, 100, 100, 100, 100, 130, 100, 22.0));
        assert(!aoc::abilities::non_homing_hits(p, 100, 100, 100, 100, 200, 100, 22.0));
        assert(!aoc::abilities::non_homing_hits(p, 0, 0, 100, 0, std::nan(""), 0, 22.0));
    }

    // ---- 5. ProjectilePath::sweeps conjunction of all four conditions -------
    // Shows sweeps requires hits_non_targets, straight(), speed > 0, and radius > 0 simultaneously.
    {
        ProjectilePath p;
        p.hits_non_targets = true;
        p.trajectory = 0;
        p.angular_speed = 0.0;
        p.speed = 100.0;
        p.radius = 50.0;
        assert(p.sweeps());

        p.hits_non_targets = false;
        assert(!p.sweeps());
        p.hits_non_targets = true;

        p.trajectory = 2;
        assert(!p.sweeps());
        p.trajectory = 0;

        p.angular_speed = 15.0;
        assert(!p.sweeps());
        p.angular_speed = 0.0;

        p.speed = 0.0;
        assert(!p.sweeps());
        p.speed = -10.0;
        assert(!p.sweeps());
        p.speed = 100.0;

        p.radius = 0.0;
        assert(!p.sweeps());
        p.radius = -5.0;
        assert(!p.sweeps());
        p.radius = 50.0;

        assert(p.sweeps());
    }

    // ---- 6. ProjectilePath::reach dual-limit interaction and zero fallbacks -
    // Shows reach picks min(range, speed * lifetime) when both positive, or whichever is positive, or zero.
    {
        ProjectilePath p;
        p.range = 1000.0; p.speed = 400.0; p.lifetime = 5.0;
        assert(p.reach() == 1000.0);

        p.range = 3000.0; p.speed = 400.0; p.lifetime = 5.0;
        assert(p.reach() == 2000.0);

        p.range = 2000.0; p.speed = 400.0; p.lifetime = 5.0;
        assert(p.reach() == 2000.0);

        p.range = 1500.0; p.speed = 500.0; p.lifetime = 0.0;
        assert(p.reach() == 1500.0);

        p.range = 1500.0; p.speed = 0.0; p.lifetime = 10.0;
        assert(p.reach() == 1500.0);

        p.range = 1500.0; p.speed = 500.0; p.lifetime = -2.0;
        assert(p.reach() == 1500.0);

        p.range = 1500.0; p.speed = -500.0; p.lifetime = 2.0;
        assert(p.reach() == 1500.0);

        p.range = 0.0; p.speed = 300.0; p.lifetime = 4.0;
        assert(p.reach() == 1200.0);

        p.range = -200.0; p.speed = 300.0; p.lifetime = 4.0;
        assert(p.reach() == 1200.0);

        p.range = 0.0; p.speed = 0.0; p.lifetime = 0.0;
        assert(p.reach() == 0.0);

        p.range = -100.0; p.speed = 0.0; p.lifetime = 0.0;
        assert(p.reach() == 0.0);
    }

    // ---- 7. Contact default values and inside() clamping --------------------
    // Shows Contact defaults to zeros, measures leave - enter, and clamps inside() to 0 when leave <= enter.
    {
        const Contact plain{};
        assert(plain.enter == 0.0);
        assert(plain.leave == 0.0);
        assert(plain.inside() == 0.0);

        const Contact separated{100.0, 350.0};
        assert(separated.inside() == 250.0);

        const Contact zero_span{400.0, 400.0};
        assert(zero_span.inside() == 0.0);

        const Contact inverted{500.0, 200.0};
        assert(inverted.inside() == 0.0);
    }

    // ---- 8. first_contact perpendicular distance tangent and outside miss ---
    // Shows first_contact handles exact radius tangent (span == 0) and misses just outside on +y and -y.
    {
        const auto tan_pos = first_contact(0, 0, 1, 0, 1000, 500, 500, 3000);
        assert(tan_pos.has_value());
        assert(tan_pos->enter == 1000.0);
        assert(tan_pos->leave == 1000.0);
        assert(tan_pos->inside() == 0.0);

        const auto out_pos = first_contact(0, 0, 1, 0, 1000, 500.01, 500, 3000);
        assert(!out_pos.has_value());

        const auto in_pos = first_contact(0, 0, 1, 0, 1000, 300, 500, 3000);
        assert(in_pos.has_value());
        assert(in_pos->enter == 600.0);
        assert(in_pos->leave == 1400.0);
        assert(in_pos->inside() == 800.0);

        const auto tan_neg = first_contact(0, 0, 1, 0, 1000, -500, 500, 3000);
        assert(tan_neg.has_value());
        assert(tan_neg->enter == 1000.0);
        assert(tan_neg->leave == 1000.0);
        assert(tan_neg->inside() == 0.0);

        const auto out_neg = first_contact(0, 0, 1, 0, 1000, -500.01, 500, 3000);
        assert(!out_neg.has_value());
    }

    // ---- 9. first_contact behind-the-caster limits and partial overlap ------
    // Shows first_contact boundary along + back < 0: exact tangent, partial overlap, and wholly behind refusal.
    {
        const auto tan_back = first_contact(0, 0, 1, 0, -500, 0, 500, 3000);
        assert(tan_back.has_value());
        assert(tan_back->enter == 0.0);
        assert(tan_back->leave == 0.0);
        assert(tan_back->inside() == 0.0);

        const auto wholly_back = first_contact(0, 0, 1, 0, -500.01, 0, 500, 3000);
        assert(!wholly_back.has_value());

        const auto partial_back = first_contact(0, 0, 1, 0, -300, 0, 500, 3000);
        assert(partial_back.has_value());
        assert(partial_back->enter == 0.0);
        assert(partial_back->leave == 200.0);
        assert(partial_back->inside() == 200.0);
    }

    // ---- 10. first_contact reach boundary and beyond-reach refusals ---------
    // Shows first_contact boundary enter > reach: exact reach limit, just inside, and beyond-reach refusal.
    {
        const auto reach_edge = first_contact(0, 0, 1, 0, 3500, 0, 500, 3000);
        assert(reach_edge.has_value());
        assert(reach_edge->enter == 3000.0);
        assert(reach_edge->leave == 3000.0);
        assert(reach_edge->inside() == 0.0);

        const auto reach_beyond = first_contact(0, 0, 1, 0, 3500.01, 0, 500, 3000);
        assert(!reach_beyond.has_value());

        const auto reach_just_in = first_contact(0, 0, 1, 0, 3499, 0, 500, 3000);
        assert(reach_just_in.has_value());
        assert(reach_just_in->enter == 2999.0);
        assert(reach_just_in->leave == 3000.0);
        assert(reach_just_in->inside() == 1.0);
    }

    // ---- 11. first_contact reach clipping leave to maximum flight reach -----
    // Shows first_contact clamps leave to reach when target center or far side extends past reach.
    {
        const auto clipped_center = first_contact(0, 0, 1, 0, 3000, 0, 500, 3000);
        assert(clipped_center.has_value());
        assert(clipped_center->enter == 2500.0);
        assert(clipped_center->leave == 3000.0);
        assert(clipped_center->inside() == 500.0);

        const auto clipped_past = first_contact(0, 0, 1, 0, 3200, 0, 500, 3000);
        assert(clipped_past.has_value());
        assert(clipped_past->enter == 2700.0);
        assert(clipped_past->leave == 3000.0);
        assert(clipped_past->inside() == 300.0);

        const auto exact_leave = first_contact(0, 0, 1, 0, 2500, 0, 500, 3000);
        assert(exact_leave.has_value());
        assert(exact_leave->enter == 2000.0);
        assert(exact_leave->leave == 3000.0);
        assert(exact_leave->inside() == 1000.0);
    }

    // ---- 12. first_contact target enclosing the origin ----------------------
    // Shows first_contact when target center is exactly at origin sets enter to 0 and clamps leave to radius.
    {
        const auto at_origin = first_contact(0, 0, 1, 0, 0, 0, 500, 3000);
        assert(at_origin.has_value());
        assert(at_origin->enter == 0.0);
        assert(at_origin->leave == 500.0);
        assert(at_origin->inside() == 500.0);
    }

    // ---- 13. first_contact non-zero origins, reverse axes, and diagonals ----
    // Shows first_contact computes coordinate-invariant results for offset origins, reverse axes, and diagonals.
    {
        const auto off_axis = first_contact(200, 100, 0, 1, 200, 1100, 500, 3000);
        assert(off_axis.has_value());
        assert(off_axis->enter == 500.0);
        assert(off_axis->leave == 1500.0);
        assert(off_axis->inside() == 1000.0);

        const auto neg_x = first_contact(1000, 0, -1, 0, 0, 0, 500, 3000);
        assert(neg_x.has_value());
        assert(neg_x->enter == 500.0);
        assert(neg_x->leave == 1500.0);

        const auto neg_x_behind = first_contact(1000, 0, -1, 0, 1600, 0, 500, 3000);
        assert(!neg_x_behind.has_value());

        const auto neg_y = first_contact(0, 500, 0, -1, 0, -500, 500, 3000);
        assert(neg_y.has_value());
        assert(neg_y->enter == 500.0);
        assert(neg_y->leave == 1500.0);

        const auto diag = first_contact(0, 0, 0.6, 0.8, 360, 980, 500, 3000);
        assert(diag.has_value());
        assert(std::abs(diag->enter - 600.0) < 1e-9);
        assert(std::abs(diag->leave - 1400.0) < 1e-9);
        assert(std::abs(diag->inside() - 800.0) < 1e-9);
    }

    // ---- 14. ProjectilePathCatalog default state and missing file handling --
    // Shows empty ProjectilePathCatalog starts empty and safely handles missing file paths for load and adopt.
    {
        ProjectilePathCatalog cat;
        assert(cat.empty());
        assert(cat.size() == 0);
        assert(cat.adopted() == 0);
        assert(cat.find("Ability_None") == nullptr);
        assert(cat.sweeping("Ability_None").empty());

        const auto missing = ProjectilePathCatalog::load("nonexistent_projectile_paths_98765.json");
        assert(missing.empty());
        assert(missing.size() == 0);
        assert(missing.adopted() == 0);
        assert(missing.find("Ability_None") == nullptr);

        auto missing_adopt = missing;
        missing_adopt.adopt_records("nonexistent_projectile_records_98765.json");
        assert(missing_adopt.adopted() == 0);
    }

    // ---- 15. ProjectilePathCatalog::load row filtering and field parsing ----
    // Shows load skips empty names and empty projectile lists, resolves fire times, and picks dynamic vs collision radius.
    const auto temp_data_path = std::filesystem::temp_directory_path() / "test_projectile_path_catalog_edges_data.json";
    const auto temp_adopt_path = std::filesystem::temp_directory_path() / "test_projectile_path_catalog_edges_adopt.json";
    std::error_code ec;
    std::filesystem::remove(temp_data_path, ec);
    std::filesystem::remove(temp_adopt_path, ec);

    {
        std::ofstream out(temp_data_path);
        out << R"({
            "records": [
                {
                    "name": "",
                    "projectiles": [{"key": 1, "speed": 100.0}]
                },
                {
                    "name": "Ability_EmptyProjectiles",
                    "projectiles": []
                },
                {
                    "name": "Ability_Main",
                    "animation_index": 0,
                    "fires": [
                        {"key": 1, "at": 1.25},
                        {"key": 2, "at": 2.50}
                    ],
                    "projectiles": [
                        {
                            "key": 1,
                            "record_id": "0x100",
                            "speed": 500.0,
                            "range": 2000.0,
                            "lifetime": 5.0,
                            "angular_speed": 0.0,
                            "trajectory": 0,
                            "ignore_non_target": false,
                            "separate_dynamic_radius": true,
                            "dynamic_radius": 150.0,
                            "collision_radius": 300.0
                        },
                        {
                            "key": 2,
                            "record_id": "257",
                            "speed": 600.0,
                            "range": 1500.0,
                            "lifetime": 4.0,
                            "angular_speed": 45.0,
                            "trajectory": 2,
                            "ignore_non_target": true,
                            "separate_dynamic_radius": false,
                            "dynamic_radius": 120.0,
                            "collision_radius": 80.0
                        },
                        {
                            "key": 3,
                            "speed": 700.0,
                            "range": 1000.0,
                            "lifetime": 2.0
                        }
                    ]
                },
                {
                    "name": "Ability_Variant",
                    "animation_index": 0,
                    "projectiles": [
                        {
                            "key": 10,
                            "speed": 400.0,
                            "range": 1000.0,
                            "lifetime": 2.0,
                            "collision_radius": 50.0,
                            "ignore_non_target": false
                        }
                    ]
                },
                {
                    "name": "Ability_Variant",
                    "animation_index": 2,
                    "projectiles": [
                        {
                            "key": 20,
                            "speed": 800.0,
                            "range": 2000.0,
                            "lifetime": 3.0,
                            "collision_radius": 90.0,
                            "ignore_non_target": false
                        }
                    ]
                }
            ]
        })";
    }

    auto loaded = ProjectilePathCatalog::load(temp_data_path);
    std::filesystem::remove(temp_data_path, ec);

    assert(!loaded.empty());
    assert(loaded.size() == 3);
    assert(loaded.adopted() == 0);

    const auto* main_paths = loaded.find("Ability_Main");
    assert(main_paths != nullptr);
    assert(main_paths->size() == 3);

    const auto& p1 = (*main_paths)[0];
    assert(p1.key == 1);
    assert(p1.record == 0x100);
    assert(p1.at == 1.25);
    assert(p1.radius == 150.0);
    assert(p1.hits_non_targets);
    assert(p1.straight());
    assert(p1.sweeps());
    assert(p1.reach() == 2000.0);

    const auto& p2 = (*main_paths)[1];
    assert(p2.key == 2);
    assert(p2.record == 257);
    assert(p2.at == 2.50);
    assert(p2.radius == 80.0);
    assert(!p2.hits_non_targets);
    assert(!p2.straight());
    assert(!p2.sweeps());

    const auto& p3 = (*main_paths)[2];
    assert(p3.key == 3);
    assert(p3.record == 0);
    assert(p3.at == 0.0);
    assert(p3.radius == 0.0);
    assert(!p3.hits_non_targets);
    assert(!p3.sweeps());

    // ---- 16. ProjectilePathCatalog::find and sweeping animation fallback ---
    // Shows find and sweeping use exact animation variant when present, or fall back to animation index 0.
    {
        const auto* var2 = loaded.find("Ability_Variant", 2);
        assert(var2 != nullptr);
        assert(var2->size() == 1);
        assert((*var2)[0].key == 20);
        assert((*var2)[0].speed == 800.0);

        const auto* var0 = loaded.find("Ability_Variant", 0);
        assert(var0 != nullptr);
        assert(var0->size() == 1);
        assert((*var0)[0].key == 10);
        assert((*var0)[0].speed == 400.0);

        const auto* var1 = loaded.find("Ability_Variant", 1);
        assert(var1 != nullptr);
        assert(var1 == var0);
        assert((*var1)[0].key == 10);

        const auto* main_fallback = loaded.find("Ability_Main", 5);
        assert(main_fallback != nullptr);
        assert(main_fallback == main_paths);

        assert(loaded.find("Ability_Absent", 0) == nullptr);
        assert(loaded.find("Ability_Absent", 2) == nullptr);

        const auto sweep2 = loaded.sweeping("Ability_Variant", 2);
        assert(sweep2.size() == 1);
        assert(sweep2[0].speed == 800.0);

        const auto sweep1 = loaded.sweeping("Ability_Variant", 1);
        assert(sweep1.size() == 1);
        assert(sweep1[0].speed == 400.0);

        assert(loaded.sweeping("Ability_Absent", 0).empty());
        assert(loaded.sweeping("Ability_EmptyProjectiles", 0).empty());
    }

    // ---- 17. ProjectilePathCatalog::adopt_records overrides and state -------
    // Shows adopt_records updates fields, translates trajectory types, skips blank ids, and tracks adopted count.
    {
        std::ofstream out(temp_adopt_path);
        out << R"({
            "records": [
                {
                    "projectile_id": ""
                },
                {
                    "projectile_id": "0x999",
                    "collision_radius": 999.0
                },
                {
                    "projectile_id": "0x100",
                    "collision_radius": 222.0,
                    "angular_speed": -5.0,
                    "hits_non_targets": true,
                    "hit_interval": 0.4,
                    "type": "PROJECTILE_Straight"
                },
                {
                    "projectile_id": "257",
                    "collision_radius": 333.0,
                    "angular_speed": 10.0,
                    "hits_non_targets": true,
                    "hit_interval": 1.5,
                    "type": "PROJECTILE_Homing"
                },
                {
                    "projectile_id": "0x201",
                    "collision_radius": 48.0,
                    "speed": 4500.0,
                    "range": 20000.0,
                    "type": "PROJECTILE_StraightToTarget"
                },
                {
                    "projectile_id": "0x203",
                    "collision_radius": 16.0,
                    "speed": 3500.0,
                    "range": 10000.0,
                    "type": "PROJECTILE_Arcing"
                },
                {
                    "projectile_id": "0x204",
                    "collision_radius": 32.0,
                    "speed": 3800.0,
                    "range": 20000.0,
                    "type": "PROJECTILE_HomingArcing"
                }
            ]
        })";
    }

    loaded.adopt_records(temp_adopt_path);
    std::filesystem::remove(temp_adopt_path, ec);

    assert(loaded.adopted() == 2);
    {
        const auto* stt = loaded.record(0x201);
        assert(stt && stt->trajectory == 1 && stt->non_homing() && !stt->homing() && !stt->straight());
        const auto* arc = loaded.record(0x203);
        assert(arc && arc->trajectory == 3 && arc->non_homing() && !arc->homing() && !arc->straight());
        const auto* harc = loaded.record(0x204);
        assert(harc && harc->trajectory == 4 && harc->homing() && !harc->non_homing() && !harc->straight());
    }

    const auto* adopted_paths = loaded.find("Ability_Main");
    assert(adopted_paths != nullptr);

    const auto& ap1 = (*adopted_paths)[0];
    assert(ap1.radius == 222.0);
    assert(ap1.angular_speed == -5.0);
    assert(ap1.hits_non_targets);
    assert(ap1.hit_interval == 0.4);
    assert(ap1.trajectory == 0);
    assert(ap1.straight());
    assert(ap1.sweeps());
    assert(ap1.hits_over(1.3) == 4);   // 1.3 / 0.4 = 3.25: 1.2 / 0.4 is 2.9999999999999996 in a double, one hit fewer

    const auto& ap2 = (*adopted_paths)[1];
    assert(ap2.radius == 333.0);
    assert(ap2.angular_speed == 10.0);
    assert(ap2.hits_non_targets);
    assert(ap2.hit_interval == 1.5);
    assert(ap2.trajectory == 2);
    assert(!ap2.straight());
    assert(!ap2.sweeps());
    assert(ap2.hits_over(3.0) == 3);

    const auto& ap3 = (*adopted_paths)[2];
    assert(ap3.radius == 0.0);
    assert(ap3.hit_interval == 0.0);

    loaded.adopt_records("missing_adopt_records.json");
    assert(loaded.adopted() == 2);

    // ---- 23. straight_vertical_contact Z-axis bounds (#1859) ---------------
    {
        using aoc::abilities::straight_vertical_contact;
        // Concentrated Scatter Shot: radius 150 cm, goblin half-height 96 cm -> 246 cm bound.
        assert(straight_vertical_contact(100.0, 100.0, 96.0, 150.0));
        assert(straight_vertical_contact(100.0, 346.0, 96.0, 150.0));
        assert(!straight_vertical_contact(100.0, 346.1, 96.0, 150.0));
        assert(straight_vertical_contact(100.0, -146.0, 96.0, 150.0));
        assert(!straight_vertical_contact(100.0, -146.1, 96.0, 150.0));
        // Targets on upper or lower church floors (+450 cm / -450 cm) are refused.
        assert(!straight_vertical_contact(100.0, 550.0, 96.0, 150.0));
        assert(!straight_vertical_contact(100.0, -350.0, 96.0, 150.0));
        // Non-finite inputs refuse cleanly.
        assert(!straight_vertical_contact(std::numeric_limits<double>::quiet_NaN(), 100.0, 96.0, 150.0));
        assert(!straight_vertical_contact(100.0, std::numeric_limits<double>::infinity(), 96.0, 150.0));
    }

    std::cout << "test_projectile_path_catalog_edges: ok\n";
    return 0;
}
