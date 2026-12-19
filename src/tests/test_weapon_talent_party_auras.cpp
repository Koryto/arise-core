// Weapon talents 6/10 (t_23a9435c): the party-aura rows -- Unstoppable, Swordmaster's Swiftness, Bullseye.
//
// Every one of these talents lands its payload through one targeting record, `Weapon_Proc_Aura`
// (CL439850, 0x5429e679e0b202bf). That record carries two distinct, correct fields:
//   * its hurt box: one SHAPE_OctreeSphere of radius 3500 cm (who the aura reaches), and
//   * ValidDistance 500 cm (the lock-on range of the record, not the aura's reach).
// This test pins, through the shipped catalogs and the real server geometry consumer, that
//   1. the catalog reads the 3500 cm octree sphere (shape 6), and keeps 500 cm as valid_distance only;
//   2. the native octree containment (`server_octree_sphere_contains`, the shape-6 branch of
//      `contains_geometry`) tests the actor's XYZ point inclusively against float(3500 + 10) cm,
//      so a recipient between 5 m and 35 m is reached, the 35 m edge is inside, beyond it is out;
//   3. the other geometry path (`server_sphere` + capsule component, `target_geometry_contains`)
//      gives the same answer for a recipient well inside and well outside;
//   4. the effect records keep the authored trigger/payload shape: 0.1 s OverrideAlways triggers,
//      OverrideAlways payloads for Unstoppable/Swiftness (reapply refreshes, never doubles) and
//      StackInPlace for Bullseye, each delivery hit naming `Weapon_Proc_Aura`.
// Party/ally/non-party recipient selection (players_in_area / allies_in_area / also_reached) needs a
// live GameServer and is NOT exercised here; those ledger cells stay UNVERIFIED.
#include "abilities/targeting_catalog.h"
#include "features/combat/data/target_geometry.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int failures = 0, checks = 0;

void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::cout << "  [FAIL] " << what << "\n";
    }
}

nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        std::cout << "cannot open " << path << "\n";
        std::exit(2);
    }
    return nlohmann::json::parse(in);
}

const nlohmann::json* named(const nlohmann::json& table, const std::string& name) {
    if (table.is_object()) {
        const auto found = table.find(name);
        return found == table.end() ? nullptr : &*found;
    }
    for (const auto& row : table)
        if (row.is_object() && row.value("name", "") == name) return &row;
    return nullptr;
}

}  // namespace

int main() {
    using aoc::combat::TargetGeometryPoint;
    const std::filesystem::path design = std::filesystem::path(AOC_REPO_ROOT) / "design";

    // 1. The catalog reading of Weapon_Proc_Aura.
    const auto catalog = aoc::abilities::TargetingCatalog::load(design / "ability-targeting.json");
    const auto* shapes = catalog.volumes_named("Weapon_Proc_Aura");
    check(shapes && shapes->size() == 1, "Weapon_Proc_Aura has exactly one hurt-box volume");
    double radius = 0;
    if (shapes && !shapes->empty()) {
        const auto& sphere = shapes->front();
        check(sphere.shape == 6, "Weapon_Proc_Aura volume is SHAPE_OctreeSphere (6)");
        check(sphere.radius == 3500.0f, "Weapon_Proc_Aura sphere radius is 3500 cm");
        check(sphere.offset_x == 0 && sphere.offset_y == 0 && sphere.offset_z == 0, "aura is centred on the owner");
        radius = sphere.radius;
    }
    const auto targeting = read_json(design / "ability-targeting.json");
    bool saw_valid_distance = false;
    for (const auto& row : targeting.is_array() ? targeting : targeting.value("records", targeting))
        if (row.is_object() && row.value("name", "") == "Weapon_Proc_Aura") {
            saw_valid_distance = row.value("valid_distance", 0.0) == 500.0;
            check(row.value("hurt_box_volumes", 0) == 1, "record keeps one hurt box");
        }
    check(saw_valid_distance, "ValidDistance stays 500 cm (lock-on), separate from the 3500 cm sphere");

    // 2. Native octree containment: inclusive XYZ test at float(3500 + kServerTargetExpansionCm).
    const TargetGeometryPoint owner{1000.0, -2000.0, 300.0};
    auto at = [&](double distance, double dz = 0) {
        return TargetGeometryPoint{owner.x + distance, owner.y, owner.z + dz};
    };
    const double edge = static_cast<float>(radius + aoc::combat::kServerTargetExpansionCm);
    check(edge == 3510.0, "native edge is 3510 cm");
    check(aoc::combat::server_octree_sphere_contains(owner, radius, owner), "owner is inside its own aura");
    for (double d : {500.0, 1000.0, 2000.0, 3000.0, 3500.0})
        check(aoc::combat::server_octree_sphere_contains(owner, radius, at(d)),
              "recipient at " + std::to_string(d) + " cm is reached");
    check(aoc::combat::server_octree_sphere_contains(owner, radius, at(edge)), "exactly at the native edge is inside");
    check(!aoc::combat::server_octree_sphere_contains(owner, radius, at(edge + 0.5)), "just past the edge is outside");
    check(!aoc::combat::server_octree_sphere_contains(owner, radius, at(4000.0)), "40 m is outside");
    // 3-D distance, not planar: 3000 across + 2000 up = 3606 cm > 3510.
    check(!aoc::combat::server_octree_sphere_contains(owner, radius, at(3000.0, 2000.0)), "height counts (XYZ)");
    check(aoc::combat::server_octree_sphere_contains(owner, radius, at(3000.0, 1500.0)), "3354 cm in 3-D is inside");

    // 3. The second geometry path agrees away from the edge (capsule bodies widen it near the edge only).
    const auto sphere = aoc::combat::server_sphere(owner, radius);
    auto body = [&](double distance) {
        return aoc::combat::capsule_target_component(at(distance), {}, 34.0, 96.0);
    };
    check(aoc::combat::target_geometry_contains(sphere, body(500.0)), "sphere path: 5 m inside");
    check(aoc::combat::target_geometry_contains(sphere, body(3000.0)), "sphere path: 30 m inside");
    check(!aoc::combat::target_geometry_contains(sphere, body(4000.0)), "sphere path: 40 m outside");

    // 4. Authored trigger/payload records.
    const auto records = read_json(design / "effect-records.json");
    const auto& hits = records.at("hits");
    const auto& effects = records.at("effects");
    // Each trigger hit applies its payload to the owner and recurses the party hit over Weapon_Proc_Aura.
    struct Relay { const char* hit; const char* payload; const char* party_hit; };
    for (const Relay& r : {Relay{"Weapon_Proc_Unstoppable", "Weapon_Proc_Unstoppable_2", "Weapon_Proc_Unstoppable_Aura"},
                           Relay{"Weapon_Proc_SwordmastersSwiftness", "Weapon_Proc_SwordmastersSwiftness_2",
                                 "Weapon_Proc_SwordmastersSwiftness_Aura"},
                           Relay{"Weapon_Proc_Bullseye_BuffHit_Apply", "Weapon_Proc_Bullseye_2",
                                 "Weapon_Proc_Bullseye_Group"}}) {
        const auto* row = named(hits, r.hit);
        bool owner_payload = false, relayed = false;
        if (row) {
            for (const auto& e : row->value("effects", nlohmann::json::array()))
                owner_payload |= e.value("effect", "") == r.payload;
            for (const auto& rec : row->value("recursive", nlohmann::json::array()))
                relayed |= rec.value("hit", "") == r.party_hit && rec.value("targeting", "") == "Weapon_Proc_Aura" &&
                           rec.value("targeting_id", "") == "0x5429e679e0b202bf";
        }
        check(owner_payload, std::string(r.hit) + " applies " + r.payload + " to the owner");
        check(relayed, std::string(r.hit) + " recurses " + r.party_hit + " over Weapon_Proc_Aura");
        const auto* party = named(hits, r.party_hit);
        bool party_payload = false;
        if (party)
            for (const auto& e : party->value("effects", nlohmann::json::array()))
                party_payload |= e.value("effect", "") == r.payload;
        check(party_payload, std::string(r.party_hit) + " applies the same payload " + r.payload);
    }
    for (const std::string hit : {"Weapon_Proc_Unstoppable_Aura", "Weapon_Proc_SwordmastersSwiftness_Aura",
                                  "Weapon_Proc_Bullseye_Group"}) {
        const auto* row = named(hits, hit);
        check(row && row->dump().find("GetSkillPurchased(GetInstigator()") != std::string::npos,
              hit + " is gated on the instigator's purchased talent");
    }
    struct Shape { const char* name; const char* stacking; const char* duration; };
    for (const Shape& s : {Shape{"Weapon_Proc_Unstoppable", "STACK_OverrideAlways", "0.1"},
                           Shape{"Weapon_Proc_SwordmastersSwiftness", "STACK_OverrideAlways", "0.1"},
                           Shape{"Weapon_Proc_Bullseye", "STACK_OverrideAlways", "0.1"},
                           Shape{"Weapon_Proc_Unstoppable_2", "STACK_OverrideAlways", "5 * EvalFormula("},
                           Shape{"Weapon_Proc_SwordmastersSwiftness_2", "STACK_OverrideAlways", "5 * EvalFormula("},
                           Shape{"Weapon_Proc_Bullseye_2", "STACK_StackInPlace", "5.0 * EvalFormula("}}) {
        const auto* row = named(effects, s.name);
        const std::string dump = row ? row->dump() : std::string{};
        check(row && dump.find(s.stacking) != std::string::npos, std::string(s.name) + " stacking " + s.stacking);
        check(row && dump.find(std::string("\"") + s.duration) != std::string::npos,
              std::string(s.name) + " duration " + s.duration);
    }

    std::cout << "test_weapon_talent_party_auras: " << (checks - failures) << "/" << checks << " passed\n";
    return failures ? 1 : 0;
}
