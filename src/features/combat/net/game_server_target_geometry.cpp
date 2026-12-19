#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/combat/data/target_geometry.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

namespace {

using Point = aoc::combat::TargetGeometryPoint;
using Rotation = aoc::combat::TargetGeometryRotation;

Point add(Point a, Point b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Point multiply(Point point, double scale) { return {point.x * scale, point.y * scale, point.z * scale}; }
Point cross(Point a, Point b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Point rotate(Rotation rotation, Point point) {
    const Point imaginary{rotation.x, rotation.y, rotation.z};
    const auto twice_cross = multiply(cross(imaginary, point), 2);
    return add(point, add(multiply(twice_cross, rotation.w), cross(imaginary, twice_cross)));
}
Rotation yaw_rotation(double yaw) {
    constexpr double half_degrees_to_radians = 3.14159265358979323846 / 360.0;
    return {0, 0, std::sin(yaw * half_degrees_to_radians), std::cos(yaw * half_degrees_to_radians)};
}
Rotation compose(Rotation a, Rotation b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

struct CapsuleDimensions {
    double radius = 0, half_height = 0;
};

struct StaticComponentModel {
    Point location;
    Rotation rotation;
    Point bounds_centre, bounds_half_extents;
    std::vector<aoc::combat::TargetCollisionPrimitive> hulls;
};

struct TargetBodies {
    std::optional<CapsuleDimensions> player;
    std::map<std::string, CapsuleDimensions> pets;
    std::map<std::string, CapsuleDimensions> mounts;
    std::set<std::string> unresolved_overlap_lineages;
    std::map<std::string, std::vector<StaticComponentModel>> static_components;
};

const TargetBodies& target_bodies(const std::filesystem::path& directory) {
    static std::map<std::filesystem::path, TargetBodies> catalogs;
    const auto [entry, added] = catalogs.emplace(directory, TargetBodies{});
    if (added) {
        std::ifstream input(directory / "cleric-target-bodies.json");
        if (!input) return entry->second;
        const auto document = nlohmann::json::parse(input, nullptr, false);
        if (!document.is_object()) return entry->second;
        const auto dimensions = [](const nlohmann::json& row) -> std::optional<CapsuleDimensions> {
            if (!row.is_object() || !row.contains("radius") || !row["radius"].is_number()
                || !row.contains("half_height") || !row["half_height"].is_number()) return std::nullopt;
            CapsuleDimensions value{row["radius"].get<double>(), row["half_height"].get<double>()};
            return std::isfinite(value.radius) && std::isfinite(value.half_height)
                && value.radius > 0 && value.half_height >= value.radius ? std::optional(value) : std::nullopt;
        };
        entry->second.player = dimensions(document.value("player", nlohmann::json::object()));
        if (const auto pets = document.find("pets"); pets != document.end() && pets->is_object())
            for (const auto& [name, row] : pets->items())
                if (const auto value = dimensions(row)) entry->second.pets.emplace(name, *value);
        if (const auto mounts = document.find("mounts"); mounts != document.end() && mounts->is_object())
            for (const auto& [name, row] : mounts->items())
                if (const auto value = dimensions(row)) entry->second.mounts.emplace(name, *value);
        if (const auto lineages = document.find("unresolved_overlap_lineages"); lineages != document.end() && lineages->is_array())
            for (const auto& lineage : *lineages)
                if (lineage.is_string()) entry->second.unresolved_overlap_lineages.insert(lineage.get<std::string>());
        const auto point_of = [](const nlohmann::json& row, const std::string& key) -> std::optional<Point> {
            const auto value = row.find(key);
            if (value == row.end() || !value->is_array() || value->size() != 3) return std::nullopt;
            for (const auto& number : *value) if (!number.is_number()) return std::nullopt;
            const Point point{(*value)[0].get<double>(), (*value)[1].get<double>(), (*value)[2].get<double>()};
            return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) ? std::optional(point) : std::nullopt;
        };
        if (const auto classes = document.find("static_components"); classes != document.end() && classes->is_object())
            for (const auto& [name, models] : classes->items()) {
                if (!models.is_array()) continue;
                for (const auto& row : models) {
                    if (!row.is_object()) continue;
                    const auto location = point_of(row, "relative_location"), centre = point_of(row, "bounds_centre");
                    const auto extents = point_of(row, "bounds_half_extents");
                    const auto rotation = row.find("relative_rotation"), hulls = row.find("hulls");
                    if (!location || !centre || !extents || rotation == row.end() || !rotation->is_array()
                        || rotation->size() != 4 || hulls == row.end() || !hulls->is_array()) continue;
                    bool valid = std::all_of(rotation->begin(), rotation->end(), [](const auto& number) { return number.is_number(); });
                    if (!valid) continue;
                    StaticComponentModel model;
                    model.location = *location;
                    model.bounds_centre = *centre;
                    model.bounds_half_extents = *extents;
                    model.rotation = {(*rotation)[0].get<double>(), (*rotation)[1].get<double>(),
                                      (*rotation)[2].get<double>(), (*rotation)[3].get<double>()};
                    for (const auto& hull : *hulls) {
                        if (!hull.is_object()) { valid = false; break; }
                        const auto vertices = hull.find("vertices"), indices = hull.find("triangle_indices");
                        if (vertices == hull.end() || !vertices->is_array() || indices == hull.end()
                            || !indices->is_array() || indices->size() % 3) { valid = false; break; }
                        aoc::combat::TargetCollisionPrimitive primitive;
                        primitive.shape = aoc::combat::TargetCollisionPrimitive::Shape::Convex;
                        for (const auto& vertex : *vertices) {
                            const auto point = point_of(nlohmann::json{{"point", vertex}}, "point");
                            if (!point) { valid = false; break; }
                            primitive.vertices.push_back(*point);
                        }
                        for (const auto& index : *indices) {
                            if (!index.is_number_unsigned() || index.get<uint64_t>() >= primitive.vertices.size()) { valid = false; break; }
                            primitive.triangle_indices.push_back(index.get<uint32_t>());
                        }
                        if (!valid || primitive.vertices.size() < 4 || primitive.triangle_indices.size() < 12) { valid = false; break; }
                        model.hulls.push_back(std::move(primitive));
                    }
                    if (valid && !model.hulls.empty()) entry->second.static_components[name].push_back(std::move(model));
                }
            }
    }
    return entry->second;
}

std::optional<bool> contains_geometry(const std::vector<aoc::abilities::AbilityReach>& shapes,
        const aoc::net::CharacterPosition& origin, double facing_degrees, double volume_scale,
        const std::vector<aoc::combat::TargetComponent>& components, Point actor_position,
        bool other_components_unresolved = false,
        double origin_standing_height_cm = aoc::world::kPlayerStandingHeightCm) {
    using namespace aoc::combat;
    if (!std::isfinite(volume_scale) || volume_scale <= 0 || !std::isfinite(facing_degrees)) return std::nullopt;
    constexpr double degrees_to_radians = 3.14159265358979323846 / 180.0;
    const double bearing = facing_degrees * degrees_to_radians;
    const double forward_x = std::cos(bearing), forward_y = std::sin(bearing);
    bool known_shape = false, unknown_shape = false;
    for (const auto& shape : shapes) {
        // None/Point mark aiming rather than a gather volume. Tank's hit
        // states also enter with their exact named record (ability id 0).
        if (shape.shape == 0 || shape.shape == 5) continue;
        if ((shape.shape != 1 && shape.shape != 2 && shape.shape != 4 && shape.shape != 6)
            || shape.rotation_pitch != 0 || shape.rotation_yaw != 0 || shape.rotation_roll != 0) {
            unknown_shape = true;
            continue;
        }
        known_shape = true;
        // EShapeOriginOffset::OFFSET_Mesh (0) is relative to UE's CharacterMesh0
        // (ActorLocation.Z - CapsuleHalfHeight = -96 cm for players, -500 cm for Tumok); applying offset_z
        // directly to the capsule centre lifted boxes like Tank_IncitingStrikes +96 cm high (#1958).
        const double origin_z = shape.origin == 0 ? (origin[2] - origin_standing_height_cm) : origin[2];
        const TargetGeometryPoint centre{
            origin[0] + (shape.offset_x * forward_x - shape.offset_y * forward_y) * volume_scale,
            origin[1] + (shape.offset_x * forward_y + shape.offset_y * forward_x) * volume_scale,
            origin_z + shape.offset_z * volume_scale};
        if (shape.shape == 6) {
            if (server_octree_sphere_contains(centre, shape.radius * volume_scale, actor_position)) return true;
            continue;
        }
        const auto volume = shape.shape == 1
            ? server_box(centre, yaw_rotation(facing_degrees),
                {shape.extent_x * volume_scale, shape.extent_y * volume_scale, shape.extent_z * volume_scale})
            : shape.shape == 2 ? server_sphere(centre, shape.radius * volume_scale)
                : server_cone(centre, {forward_x, forward_y, 0}, shape.angle,
                    static_cast<float>(shape.min_reach * volume_scale), static_cast<float>(shape.max_reach * volume_scale));
        for (const auto& component : components)
            if (target_geometry_contains(volume, component)) return true;
    }
    if (!known_shape || unknown_shape || other_components_unresolved) return std::nullopt;
    return false;
}

}  // namespace

std::optional<std::array<double, 2>> GameServer::mount_capsule(uint64_t actor) {
    const auto owner = mount_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || !client->active_mount || client->active_mount->actor.ObjectId != actor) return std::nullopt;
    const auto& dimensions = target_bodies(config_.design_directory).mounts;
    // Use the class actually opened, including an equipped mount cosmetic.
    // A mount absent from the client export has unknown geometry; the
    // owning player's capsule is not a substitute for its creature body.
    const auto found = dimensions.find(client->active_mount->class_path);
    if (found == dimensions.end()) return std::nullopt;
    return std::array<double, 2>{found->second.radius, found->second.half_height};
}

double GameServer::widest_zone_body_cm() {
    const auto& bodies = target_bodies(config_.design_directory);
    double widest = aoc::world::kDefaultNpcBodyRadiusCm * std::max(config_.combat.body_radius_scale, 1.0);
    if (bodies.player) widest = std::max(widest, bodies.player->radius);
    for (const auto& [kind, body] : bodies.pets) widest = std::max(widest, body.radius);
    for (const auto& [kind, body] : bodies.mounts) widest = std::max(widest, body.radius);
    return widest;
}

double GameServer::zone_body_reach_cm(const aoc::abilities::LingeringZone* record, double radius) {
    double bound = aoc::world::LingeringZones::farthest(record, radius);
    if (record && !record->targeting.empty())
        if (const auto* shapes = targeting_catalog().volumes_named(record->targeting))
            bound = std::max(bound, aoc::abilities::bound_of(*shapes));
    // The expansion on every axis of a box, as `land_sweep`'s bound counts it.
    return aoc::world::reach_with_body(bound + std::sqrt(3.0) * aoc::combat::kServerTargetExpansionCm,
                                       widest_zone_body_cm());
}

std::optional<aoc::world::NpcCombatant> GameServer::pet_body(uint64_t actor) {
    const auto owner = pet_owner_of(actor);
    const auto* client = owner ? clients_.find(*owner) : nullptr;
    if (!client || !client->active_pet || !pet_effects_.alive(actor)) return std::nullopt;
    const auto& pet = *client->active_pet;
    const auto& bodies = target_bodies(config_.design_directory);
    const auto found = bodies.pets.find(pet.kind);
    if (found == bodies.pets.end()) return std::nullopt;
    aoc::world::NpcCombatant body;
    body.actor_guid = actor;
    body.id = pet.name;
    body.x = pet.where[0]; body.y = pet.where[1]; body.z = pet.where[2];
    body.health = static_cast<int32_t>(std::ceil(pet.pools.health));
    body.max_health = static_cast<int32_t>(std::ceil(pet.pools.max_health));
    body.body_radius_cm = found->second.radius;
    auto dimensions = std::make_shared<aoc::world::MonsterDefinition>();
    dimensions->body_radius_cm = found->second.radius;
    dimensions->standing_height_cm = found->second.half_height + aoc::world::kGroundClearanceCm;
    body.monster_definition = std::move(dimensions);
    return body;
}

std::optional<bool> GameServer::target_shapes_contain_player(
        const std::vector<aoc::abilities::AbilityReach>& shapes,
        const aoc::net::CharacterPosition& origin, double facing_degrees,
        const aoc::net::CharacterPosition& player_position, double volume_scale,
        std::optional<double> target_facing_degrees, double origin_standing_height_cm) {
    const auto& bodies = target_bodies(config_.design_directory);
    if (shapes.empty() || !bodies.player) return std::nullopt;
    if (!target_facing_degrees && std::any_of(shapes.begin(), shapes.end(), [](const auto& shape) { return shape.shape == 4; }))
        return std::nullopt;
    return contains_geometry(shapes, origin, facing_degrees, volume_scale,
        {aoc::combat::capsule_target_component({player_position[0], player_position[1], player_position[2]}, yaw_rotation(target_facing_degrees.value_or(0)),
            bodies.player->radius, bodies.player->half_height)},
        {player_position[0], player_position[1], player_position[2]}, false, origin_standing_height_cm);
}

std::optional<bool> GameServer::target_volume_contains_player(uint64_t ability_id, const std::string& targeting_record,
        const aoc::net::CharacterPosition& origin, double facing_degrees,
        const aoc::net::CharacterPosition& player_position, double volume_scale, uint64_t targeting_id,
        std::optional<double> target_facing_degrees) {
    const auto* ability = ability_id ? ability_catalog().find(ability_id) : nullptr;
    if ((ability_id && !ability) || (!ability && targeting_record.empty())) return std::nullopt;
    const auto* shapes = targeting_record.empty() ? targeting_catalog().volumes_of(ability->name)
                                                 : targeting_catalog().volumes_named(targeting_record, targeting_id);
    if (!shapes) return std::nullopt;
    return target_shapes_contain_player(*shapes, origin, facing_degrees, player_position, volume_scale,
        target_facing_degrees, aoc::world::kPlayerStandingHeightCm);
}

std::optional<bool> GameServer::target_volume_contains(uint64_t ability_id, const std::string& targeting_record,
        const aoc::net::CharacterPosition& origin, double facing_degrees, uint64_t target_actor,
        double volume_scale, uint64_t targeting_id) {
    using namespace aoc::combat;
    const auto* ability = ability_id ? ability_catalog().find(ability_id) : nullptr;
    // Area helpers may supply a known targeting record without an enclosing ability id.
    if ((ability_id && !ability) || (!ability && targeting_record.empty()) || !target_actor
        || !std::isfinite(volume_scale) || volume_scale <= 0 || !std::isfinite(facing_degrees)) return std::nullopt;
    const auto* shapes = targeting_record.empty() ? targeting_catalog().volumes_of(ability->name)
                                                 : targeting_catalog().volumes_named(targeting_record, targeting_id);
    if (!shapes || shapes->empty()) return std::nullopt;
    const auto& bodies = target_bodies(config_.design_directory);
    std::optional<TargetComponent> component;
    std::vector<TargetComponent> additional_components;
    bool other_components_unresolved = false;
    // Root capsules inherit Pawn QueryAndPhysics and explicitly overlap
    // Weapon in current NPCPawn/PlayerPawn. ACharacter assigns the mesh
    // CharacterMesh profile, whose Weapon response is Ignore. Its separate
    // SetGenerateOverlapEvents(false) does not disable explicit queries.
    // Source: protocol-ref, protocol-ref and current Blueprint
    // BodyInstance overrides; see docs/cleric-fixes.md.
    const auto* npc_body = npc_combat().find(target_actor);
    const auto owner = npc_body ? std::optional<std::string>{} : pet_owner_of(target_actor);
    if (owner) {
        const auto* client = clients_.find(*owner);
        if (!client || !client->active_pet) return std::nullopt;
        const auto& pet = *client->active_pet;
        const auto dimensions = bodies.pets.find(pet.kind);
        if (dimensions == bodies.pets.end()) return std::nullopt;
        // Current Pet_Summoner_Parent has 100/45, with Mystic's half-height
        // override 200. Its mesh retains Weapon Ignore. Target dimensions
        // stay separate from the Summoner's positioning rules.
        component = capsule_target_component({pet.where[0], pet.where[1], pet.where[2]}, yaw_rotation(pet.facing),
            dimensions->second.radius, dimensions->second.half_height);
    } else if (const auto owner = mount_owner_of(target_actor)) {
        const auto* client = clients_.find(*owner);
        const auto dimensions = mount_capsule(target_actor);
        if (!client || !client->active_mount || !dimensions) return std::nullopt;
        const auto& mount = *client->active_mount;
        component = capsule_target_component({mount.where[0], mount.where[1], mount.where[2]}, yaw_rotation(mount.facing),
            (*dimensions)[0], (*dimensions)[1]);
    } else if (const auto* npc = npc_body) {
        std::shared_ptr<const aoc::world::MonsterDefinition> resolved;
        const auto* definition = npc->monster_definition.get();
        if (!definition && !npc->archetype.empty())
            if (const auto* loaded = monster_spawns_.loaded()) {
                try { resolved = loaded->find(npc->archetype); }
                catch (const std::exception&) { return std::nullopt; }
                definition = resolved.get();
            }
        if (!definition && caravans_.is_wagon(target_actor)) {
            // ABaseTrailerVehicle (protocol-ref, CreateTrailerCollisionBox protocol-ref,
            // Caravan_Base.json:400): the root CollisionCylinder capsule (radius 34,
            // half-height 96) and TrailerTargetCollision box (extent 280x180x200 at
            // TrailerMesh Z -96 + TrailerCollisionZOffset +225 = +129 behind the horse)
            // both overlap ECC_Weapon (#1157).
            const auto actor_rotation = yaw_rotation(npc_facing(*npc));
            component = capsule_target_component({npc->x, npc->y, npc->z}, actor_rotation, 34.0, 96.0);
            const Point trailer_centre = add({npc->x, npc->y, npc->z}, rotate(actor_rotation, {-370.0, 0.0, 129.0}));
            const Point half_extents{280.0, 180.0, 200.0};
            aoc::combat::TargetCollisionPrimitive box;
            box.shape = aoc::combat::TargetCollisionPrimitive::Shape::Box;
            box.centre = trailer_centre;
            box.rotation = actor_rotation;
            box.half_extents = half_extents;
            const auto x = rotate(actor_rotation, {half_extents.x, 0, 0});
            const auto y = rotate(actor_rotation, {0, half_extents.y, 0});
            const auto z = rotate(actor_rotation, {0, 0, half_extents.z});
            aoc::combat::TargetComponent trailer;
            trailer.primitives.push_back(box);
            trailer.impact_point = trailer_centre;
            trailer.cone_bounds = {trailer_centre, {}, {std::abs(x.x) + std::abs(y.x) + std::abs(z.x),
                std::abs(x.y) + std::abs(y.y) + std::abs(z.y), std::abs(x.z) + std::abs(y.z) + std::abs(z.z)}};
            additional_components.push_back(std::move(trailer));
        } else if (!definition && is_ship_hull(target_actor)) {
            // A ship's hull (docs/boats.md 4.15): no cooked collision of the Corsair is read here, so a sphere of the hull body's reach
            // (config/boats.json ship_hull_radius_cm) round its root. INFERRED.
            const double radius = npc->body_radius_cm;
            if (!(radius > 0)) return std::nullopt;
            component = capsule_target_component({npc->x, npc->y, npc->z}, yaw_rotation(npc_facing(*npc)), radius, radius);
        } else {
            if (!definition) return std::nullopt;
            // MonsterCatalog already resolves capsule dimensions and applies
            // the same DefaultScale the actor emitter sends. Subtract the
            // standing clearance once; it is not part of CapsuleHalfHeight.
            const double radius = npc->body_radius_cm > 0 ? npc->body_radius_cm : definition->body_radius_cm;
            const double half_height = definition->standing_height_cm - aoc::world::kGroundClearanceCm;
            if (!(radius > 0 && half_height >= radius)) return std::nullopt;
            const auto actor_rotation = yaw_rotation(npc_facing(*npc));
            component = capsule_target_component({npc->x, npc->y, npc->z}, actor_rotation, radius, half_height);
            for (const auto& lineage : definition->inheritance) {
                const auto dot = lineage.rfind('.');
                const auto class_name = dot == std::string::npos ? lineage : lineage.substr(dot + 1);
                if (bodies.unresolved_overlap_lineages.contains(class_name)) other_components_unresolved = true;
                if (const auto models = bodies.static_components.find(class_name); models != bodies.static_components.end())
                    for (const auto& model : models->second) {
                        TargetComponent extra;
                        const auto rotation = compose(actor_rotation, model.rotation);
                        const auto translation = add({npc->x, npc->y, npc->z}, rotate(actor_rotation, multiply(model.location, definition->scale)));
                        extra.impact_point = translation;
                        extra.primitives = model.hulls;
                        for (auto& hull : extra.primitives) {
                            hull.centre = translation;
                            hull.rotation = rotation;
                            for (auto& vertex : hull.vertices) vertex = multiply(vertex, definition->scale);
                        }
                        const auto centre = add(translation, rotate(rotation, multiply(model.bounds_centre, definition->scale)));
                        const auto x = rotate(rotation, {model.bounds_half_extents.x * definition->scale, 0, 0});
                        const auto y = rotate(rotation, {0, model.bounds_half_extents.y * definition->scale, 0});
                        const auto z = rotate(rotation, {0, 0, model.bounds_half_extents.z * definition->scale});
                        // Generic primitive branch protocol-ref reads the actual
                        // world Bounds and returns an identity quaternion.
                        extra.cone_bounds = {centre, {}, {std::abs(x.x) + std::abs(y.x) + std::abs(z.x),
                            std::abs(x.y) + std::abs(y.y) + std::abs(z.y), std::abs(x.z) + std::abs(y.z) + std::abs(z.z)}};
                        additional_components.push_back(std::move(extra));
                    }
            }
        }
    } else {
        const auto character = character_effects_.character_of(target_actor);
        const auto key = character ? caster_of(*character) : std::nullopt;
        const auto* client = key ? clients_.find(*key) : nullptr;
        if (!client || !client->position_current || !bodies.player) return std::nullopt;
        const auto& position = *client->position_current;
        // Actual live pawn/CDO measurement: docs/character-customization-wire.md,
        // "The dwarf floats": half-height96, radius22, unscaled for both races.
        component = capsule_target_component({position[0], position[1], position[2]}, yaw_rotation(client->facing_deg),
            bodies.player->radius, bodies.player->half_height);
    }
    // A known capsule hit is sufficient because native gather deduplicates
    // actors. A capsule miss does not establish a custom skeletal miss:
    // Skla's 30 physics bodies and Tapmaster's weapon sockets need their
    // current animation/bone poses; the rock class has a convex static mesh.
    const auto actor_position = component->impact_point;
    additional_components.push_back(std::move(*component));
    return contains_geometry(*shapes, origin, facing_degrees, volume_scale, additional_components,
        actor_position, other_components_unresolved);
}
