#pragma once
// How a projectile travels, and what it is allowed to hit on the way
// (docs/abilities.md).
//
// This server models every projectile the same way: it leaves at the
// animation's notify and arrives at the selected target a flight later. For a
// homing bolt that is right, and the design data says so --
//
//     Mage_Frostbolt    trajectory 2, angular speed 135, ignore_non_target
//     Mage_Firebolt     trajectory 2, ignore_non_target
//     Mage_ArcaneVolley trajectory 2, angular speed 200..600, ignore_non_target
//
// -- and for a projectile that flies straight it is wrong:
//
//     Mage_BallLightning  trajectory 0, angular speed 0, radius 500 cm,
//                         ignore_non_target FALSE
//     Mage_Meteor         trajectory 0, radius 300 cm, ignore_non_target FALSE
//
// `Mage_BallLightning` is a slow orb -- 3.5 m/s over thirty metres -- with a
// five-metre collision sphere that does not ignore non-targets. It is meant
// to roll forward and catch whatever it passes. This server aimed it at
// whatever the player had selected instead, so it hurt a mob standing behind
// the caster and nothing standing in front.
//
// THE EXPORT WAS CHECKED BEFORE IT WAS BUILT ON
// ---------------------------------------------
// `design/projectile-trajectories.json` says of itself that it came from
// "saved live records ... from feature/attack-impact-timing" -- that is, out
// of a running client, on another branch, by another hand. Every field this
// file reads was therefore read again out of the design database on disk and
// compared, by walking `FProjectileRecordBase` from the `EProjectileType::`
// enum it writes as text:
//
//     ProjectileType          at the anchor   Frostbolt PROJECTILE_Homing,
//                                             BallLightning PROJECTILE_Straight,
//                                             Meteor_Projectile HomingArcing,
//                                             Meteor_Roller Straight
//     DesiredAngularSpeed     anchor + 6      Frostbolt 135, Ball 0
//     SphereCollisionRadius   anchor - 28     Frostbolt 16, Ball 500, Roller 300
//     bIgnoreNonTarget        anchor - 11     the only byte in the thirty-two
//                                             before the anchor that agrees
//                                             with the export across all five
//                                             records
//
// All four agree with the export. This reads the part a server needs, not
// the arc itself.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <fstream>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// One projectile an ability fires, as the design data describes its flight.
struct ProjectilePath {
    int key = 0;              // which hit of the ability it carries
    uint64_t record = 0;      // the projectile record, to read its own numbers by
    double at = 0;            // montage seconds: when the notify fires it
    double speed = 0;         // cm/s
    double range = 0;         // cm; how far it may travel
    double lifetime = 0;      // seconds; whichever ends first
    double radius = 0;        // its collision sphere, cm
    double angular_speed = 0; // degrees/s it may steer; zero does not steer
    int trajectory = 0;       // EProjectileType (client type layout): 0 Straight, 1 StraightToTarget, 2 Homing, 3 Arcing, 4 HomingArcing
    bool hits_non_targets = false;   // the record's `ignore_non_target`, inverted
    // `ProjectileHitInterval`: seconds between hits on the same target while
    // the projectile is inside it. Zero hits once. Ball Lightning carries
    // 0.5, and with a five-metre sphere at 3.5 m/s it spends about three
    // seconds inside whatever it passes -- so it is meant to hit six times,
    // not once. Read from the design database by
    // `design generator`; the other export does not have it.
    double hit_interval = 0;

    /// EProjectileType integer value for a record's `type` string, or -1 if unknown.
    static int trajectory_of(std::string_view type) {
        if (type == "PROJECTILE_Straight") return 0;
        if (type == "PROJECTILE_StraightToTarget") return 1;
        if (type == "PROJECTILE_Homing") return 2;
        if (type == "PROJECTILE_Arcing") return 3;
        if (type == "PROJECTILE_HomingArcing") return 4;
        return -1;
    }

    /// How many times it hits a body it passes through, given how long it
    /// takes to cross it.
    int hits_over(double seconds) const {
        if (!(hit_interval > 0) || !(seconds > 0)) return 1;
        return 1 + static_cast<int>(seconds / hit_interval);
    }

    /// Whether it hits what it is inside again and again rather than once:
    /// a flight that `GameServer::fly_orb` sweeps tick by tick.
    bool repeats() const { return hit_interval > 0; }

    /// Whether it flies where it was pointed rather than to a target.
    bool straight() const { return trajectory == 0 && angular_speed <= 0; }

    /// Whether it steers onto its target (`PROJECTILE_Homing` or `PROJECTILE_HomingArcing`).
    bool homing() const { return trajectory == 2 || trajectory == 4; }

    /// Whether it flies along a fixed launch line or arc without homing
    /// (`PROJECTILE_Straight`, `PROJECTILE_StraightToTarget`, or `PROJECTILE_Arcing`).
    bool non_homing() const { return trajectory == 0 || trajectory == 1 || trajectory == 3; }

    /// Whether a creature throws it at a spot rather than a target, with
    /// `attacks.arcing_at_spot` (#1788): `PROJECTILE_HomingArcing` with no
    /// steering (`DesiredAngularSpeed` 0) AND `hits_non_targets` true --
    /// GoblinShaman_OozingBomb_Projectile, GoblinShaman_FireBomb_Projectile.
    /// Single-target HomingArcing throws with `hits_non_targets == false`
    /// (Birdperson_ThrowMuck_*, Bandit_Captain_Homahawk, etc.) remain homing (#1967).
    bool lands_at_spot() const { return trajectory == 4 && angular_speed <= 0 && hits_non_targets; }

    /// Whether this server should sweep it along its path.
    ///
    /// All four, because each one alone is not enough: a homing bolt that
    /// does not ignore non-targets still ends at its target, and a straight
    /// one with no collision sphere has nothing to sweep with.
    bool sweeps() const {
        return hits_non_targets && straight() && speed > 0 && radius > 0;
    }

    /// How far it gets before it stops, whichever limit comes first.
    double reach() const {
        const auto travelled = lifetime > 0 ? speed * lifetime : 0.0;
        if (range > 0 && travelled > 0) return std::min(range, travelled);
        return range > 0 ? range : travelled;
    }
};

/// How long a homing projectile takes to reach a target that stands still
/// `distance_cm` away, when it leaves `offset_deg` off the bearing to it.
///
/// A homing bolt (`Mage_Frostbolt`: trajectory 2, 135 degrees a second) leaves
/// the way the caster faces at the release and steers towards its target at no
/// more than `angular_speed` degrees a second. Aimed straight at it the flight
/// is distance over speed; a caster who turned away during the cast sends it
/// round an arc first, and the arc is longer. The path is stepped at a
/// millisecond: the heading turns towards the target by at most one step's
/// steering, the position advances by one step's speed. Zero offset gives
/// exactly distance over speed, so a bolt thrown at its target is timed as it
/// always was.
///
/// A projectile that cannot close in (the target stands inside its turning
/// circle) would orbit for ever; it is timed as the full-steering turn plus the
/// straight run instead, which is longer than any path that does arrive.
double homing_flight_seconds(double distance_cm, double offset_deg, double speed, double angular_speed);

/// How many hit ticks a repeating straight projectile has: one at its release
/// and one every `interval` seconds after it while the distance it has flown,
/// `speed * tick * interval`, is still within `reach_cm`. Ball Lightning's
/// 3000 cm at 350 cm/s, every 0.5 s, is 18: the last one 8.5 s out, 2975 cm
/// along. Zero when any of the three is not positive.
int flight_ticks(double speed, double reach_cm, double interval);

/// How far the point (`x`, `y`) is from the stretch of line a straight
/// projectile's centre covered from (`from_x`, `from_y`) to (`to_x`, `to_y`),
/// in centimetres: the distance to the nearest point of that segment. Equal
/// ends make it a point.
///
/// `GameServer::fly_orb` asks this once per tick with the segment flown since
/// the previous tick, so a body between two tick positions is still touched:
/// `Mage_Meteor_Projectile_Roller` moves 575 cm a tick against a 300 cm
/// sphere, and a body checked only at the tick positions slips through the
/// gap. Flat, as `first_contact` is.
double segment_distance(double from_x, double from_y, double to_x, double to_y, double x, double y);

/// Where along its flight a straight projectile first touches a body, in
/// centimetres from the origin, or nothing when it never does.
///
/// Flat, the way a lingering zone is flat: a field on the ground catches what
/// stands on it, and an orb rolling forward catches what stands in front of
/// it. Height is not modelled anywhere in this server's combat yet, and
/// pretending to here would only make the miss harder to read.
///
/// The radii add: the projectile is a sphere and so is the body, so they
/// touch when their centres are closer than the sum. A contact behind the
/// origin does not count -- a ball fired forward does not hit what is behind
/// the caster, which is exactly the bug this exists to end.
struct Contact {
    double enter = 0;   // centimetres from the origin where it first touches
    double leave = 0;   // and where it stops touching, both along the path
    double inside() const { return std::max(0.0, leave - enter); }
};

inline std::optional<Contact> first_contact(double origin_x, double origin_y,
                                            double dir_x, double dir_y,
                                            double target_x, double target_y,
                                            double radius, double reach) {
    const double to_x = target_x - origin_x, to_y = target_y - origin_y;
    const double along = to_x * dir_x + to_y * dir_y;
    const double square = to_x * to_x + to_y * to_y - along * along;
    const double span = radius * radius - std::max(0.0, square);
    if (span < 0) return std::nullopt;                 // it passes too wide
    const double back = std::sqrt(span);
    if (along + back < 0) return std::nullopt;         // wholly behind the caster
    const double enter = std::max(0.0, along - back);
    if (enter > reach) return std::nullopt;            // it stops before it gets there
    // How long it stays inside is what decides how many times it hits, so the
    // far side matters as much as the near one -- and the reach cuts it short
    // if the projectile runs out of flight while still overlapping.
    return Contact{enter, std::min(reach, along + back)};
}

/// Whether a straight projectile's collision sphere travelling horizontally at
/// `origin_z` overlaps a vertical target capsule centred at `target_z` with
/// half height `target_half_height_cm`.
///
/// `FProjectileRecordBase::bUseSphereCollision` / `SphereCollisionRadius`
/// (client type layout) tests a 3D sphere against each
/// body's capsule, not an infinite vertical cylinder (#1859).
inline bool straight_vertical_contact(double origin_z, double target_z,
                                      double target_half_height_cm,
                                      double projectile_radius_cm) {
    if (!std::isfinite(origin_z) || !std::isfinite(target_z) ||
        !std::isfinite(target_half_height_cm) || !std::isfinite(projectile_radius_cm))
        return false;
    const double half_h = std::max(0.0, target_half_height_cm);
    const double radius = std::max(0.0, projectile_radius_cm);
    return std::abs(target_z - origin_z) <= half_h + radius;
}

/// Whether a creature's projectile flies a line or an arc of its own rather
/// than onto its target: a non-homing one, or with `attacks.arcing_at_spot`
/// one that `lands_at_spot` (#1788).
inline bool flies_on_its_own(const ProjectilePath& path, bool arcing_at_spot) {
    return path.non_homing() || (arcing_at_spot && path.lands_at_spot());
}

/// Whether a non-homing projectile launched from (`origin_x`, `origin_y`) aimed at
/// (`aim_x`, `aim_y`) intersects a target cylinder of radius `target_radius_cm` at
/// (`target_x`, `target_y`).
/// - `PROJECTILE_Arcing` (3), and a `lands_at_spot` one: hits within `path.radius + target_radius_cm`
///   of the aimed point.
/// - `PROJECTILE_Straight` (0) / `PROJECTILE_StraightToTarget` (1): sweeps along the launch
///   ray from origin through aim up to `path.reach()` (`first_contact`).
inline bool non_homing_hits(const ProjectilePath& path, double origin_x, double origin_y,
                            double aim_x, double aim_y, double target_x, double target_y,
                            double target_radius_cm) {
    if (!std::isfinite(origin_x) || !std::isfinite(origin_y) || !std::isfinite(aim_x) ||
        !std::isfinite(aim_y) || !std::isfinite(target_x) || !std::isfinite(target_y) ||
        !std::isfinite(target_radius_cm))
        return false;
    const double proj_radius = std::isfinite(path.radius) ? std::max(0.0, path.radius) : 0.0;
    const double hit_radius = proj_radius + std::max(0.0, target_radius_cm);
    if (path.trajectory == 3 || path.lands_at_spot()) {
        const double offset = std::hypot(target_x - aim_x, target_y - aim_y);
        return std::isfinite(offset) && offset <= hit_radius;
    }
    const double flies = path.reach();
    if (!(flies > 0.0)) return false;
    const double dx = aim_x - origin_x;
    const double dy = aim_y - origin_y;
    const double len = std::hypot(dx, dy);
    if (!(len > 1e-6)) {
        const double offset = std::hypot(target_x - aim_x, target_y - aim_y);
        return std::isfinite(offset) && offset <= hit_radius;
    }
    return first_contact(origin_x, origin_y, dx / len, dy / len,
                         target_x, target_y, hit_radius, flies).has_value();
}

class ProjectilePathCatalog {
public:
    /// A missing file leaves the catalog empty, which means every projectile
    /// keeps the aimed-at-the-target behaviour it had.
    static ProjectilePathCatalog load(const std::filesystem::path& path) {
        ProjectilePathCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto name = row.value("name", std::string{});
            if (name.empty()) continue;
            const auto animation = row.value("animation_index", 0);
            // When each projectile leaves, by the key its notify names.
            std::map<int, double> fires;
            for (const auto& fire : row.value("fires", nlohmann::json::array()))
                fires[fire.value("key", 0)] = fire.value("at", 0.0);
            std::vector<ProjectilePath> paths;
            for (const auto& entry : row.value("projectiles", nlohmann::json::array())) {
                ProjectilePath path;
                path.key = entry.value("key", 0);
                const auto id = entry.value("record_id", std::string{});
                if (!id.empty()) path.record = std::stoull(id, nullptr, 0);
                const auto fire = fires.find(path.key);
                path.at = fire == fires.end() ? 0.0 : fire->second;
                path.speed = entry.value("speed", 0.0);
                path.range = entry.value("range", 0.0);
                path.lifetime = entry.value("lifetime", 0.0);
                path.angular_speed = entry.value("angular_speed", 0.0);
                path.trajectory = entry.value("trajectory", 0);
                // The record says what to ignore; a server wants to know what
                // to hit, so it is carried the way round it is used.
                path.hits_non_targets = !entry.value("ignore_non_target", true);
                // A projectile may carry a radius for a moving target of its
                // own. `separate_dynamic_radius` is the record's own flag for
                // which of the two applies.
                path.radius = entry.value("separate_dynamic_radius", false)
                            ? entry.value("dynamic_radius", 0.0)
                            : entry.value("collision_radius", 0.0);
                paths.push_back(path);
            }
            if (!paths.empty()) catalog.paths_[{name, animation}] = std::move(paths);
        }
        return catalog;
    }

    /// The numbers read from the design database, over the ones the other
    /// export carries.
    ///
    /// Only the fields whose offsets hold everywhere: the collision radius,
    /// the steering, the type and `bIgnoreNonTarget` all agree with the other
    /// export in 35 of 35 records, and the hit interval it does not have at
    /// all. Speed, range and lifetime stay where they are -- their offsets
    /// drift and agree in only 29 of 35, so reading them here would be
    /// reading them wrong (design generator).
    void adopt_records(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json document;
        input >> document;
        std::map<uint64_t, nlohmann::json> by_id;
        records_.clear();
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto id = row.value("projectile_id", std::string{});
            if (id.empty()) continue;
            const auto record = std::stoull(id, nullptr, 0);
            by_id[record] = row;
            // An alternate branch may fire a projectile absent from the
            // primary montage's trajectory export (Scatter Shot key 9).
            // Keep its authored flight separately; it is not a primary fire.
            ProjectilePath path;
            path.record = record;
            path.speed = row.value("speed", 0.0);
            path.range = row.value("range", 0.0);
            path.lifetime = row.value("lifetime", 0.0);
            path.radius = row.value("collision_radius", 0.0);
            path.angular_speed = row.value("angular_speed", 0.0);
            path.hits_non_targets = row.value("hits_non_targets", false);
            path.hit_interval = row.value("hit_interval", 0.0);
            const auto type = row.value("type", std::string{});
            path.trajectory = ProjectilePath::trajectory_of(type);
            records_[record] = path;
        }
        for (auto& [key, paths] : paths_) {
            for (auto& path : paths) {
                const auto found = by_id.find(path.record);
                if (found == by_id.end()) continue;
                path.radius = found->second.value("collision_radius", path.radius);
                path.angular_speed = found->second.value("angular_speed", path.angular_speed);
                path.hits_non_targets = found->second.value("hits_non_targets",
                                                            path.hits_non_targets);
                path.hit_interval = found->second.value("hit_interval", 0.0);
                const auto type = found->second.value("type", std::string{});
                if (const int parsed = ProjectilePath::trajectory_of(type); parsed >= 0)
                    path.trajectory = parsed;
                ++adopted_;
            }
        }
    }
    size_t adopted() const { return adopted_; }

    const ProjectilePath* record(uint64_t id) const {
        const auto found = records_.find(id);
        return found == records_.end() ? nullptr : &found->second;
    }

    const std::vector<ProjectilePath>* find(std::string_view name, int animation = 0) const {
        auto it = paths_.find({std::string(name), animation});
        // An ability whose montage has no variant of that index uses its
        // first, the same fallback the timing records use.
        if (it == paths_.end()) it = paths_.find({std::string(name), 0});
        return it == paths_.end() ? nullptr : &it->second;
    }

    /// The projectiles of that ability this server should sweep, if any.
    std::vector<ProjectilePath> sweeping(std::string_view name, int animation = 0) const {
        std::vector<ProjectilePath> out;
        const auto* found = find(name, animation);
        if (!found) return out;
        std::copy_if(found->begin(), found->end(), std::back_inserter(out),
                     [](const ProjectilePath& path) { return path.sweeps(); });
        return out;
    }

    bool empty() const { return paths_.empty(); }
    size_t size() const { return paths_.size(); }

private:
    std::map<std::pair<std::string, int>, std::vector<ProjectilePath>> paths_;
    std::map<uint64_t, ProjectilePath> records_;
    size_t adopted_ = 0;
};
}
