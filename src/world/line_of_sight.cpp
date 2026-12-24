// Holds the bodies for line_of_sight.h; its file comment explains the thing.
#include "world/line_of_sight.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

LineOfSight::LineOfSight(const TerrainHeights* terrain, const StructureCollision* structures, LosOptions options,
                         const TerrainHoles* holes)
    : terrain_(terrain), structures_(structures), holes_(holes), options_(options) {}

StructureCollision::Filter LineOfSight::filter(bool world_static_only) const {
    StructureCollision::Filter f;
    f.require = 0;
    f.skip = StructureCollision::kNullArea;
    f.two_sided = true;
    if (!world_static_only && options_.skip_blocking_volumes) f.skip |= StructureCollision::kBlockingVolume;
    return f;
}

bool LineOfSight::terrain_crosses(const double a[3], const double b[3]) const {
    if (!has_terrain()) return false;
    const double dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
    const double step = options_.terrain_step_cm > 1.0 ? options_.terrain_step_cm : 1.0;
    const double length = std::hypot(dx, dy);
    if (!std::isfinite(length)) return false;
    // At most 10 km of samples: no creature looks farther.
    const int n = std::clamp(static_cast<int>(std::ceil(length / step)), 1, 10000);
    int side = 0, first = 0;
    bool changed = false, blocked = false;
    const auto finish_run = [&] {
        // Both ends of this intact run under the surface: a cave the landscape is drawn over.
        if (changed && !(first == -1 && side == -1)) blocked = true;
        side = first = 0;
        changed = false;
    };
    for (int i = 0; i <= n; ++i) {
        const double f = static_cast<double>(i) / n;
        const double x = a[0] + dx * f, y = a[1] + dy * f;
        if (holes_ && holes_->hole(x, y)) {
            // A painted visibility hole (cave/dungeon mouth, #1940) ends the intact run.
            // Its cave exemption must not erase an obstruction in another run.
            finish_run();
            continue;
        }
        const auto ground = terrain_->ground(x, y);
        if (!ground) continue;
        const double z = a[2] + dz * f;
        int s = 0;
        if (z >= *ground) s = 1;
        else if (z < *ground - options_.terrain_tolerance_cm) s = -1;
        if (s == 0) continue;
        if (first == 0) first = s;
        if (side != 0 && s != side) changed = true;
        side = s;
    }
    finish_run();
    return blocked;
}

LosBlock LineOfSight::segment(const double a[3], const double b[3], StructureCollision::Filter f, uint32_t& mesh) const {
    if (terrain_crosses(a, b)) return LosBlock::Terrain;
    if (has_structures())
        if (const auto hit = structures_->segment(a, b, f)) {
            mesh = hit->mesh;
            return LosBlock::Structure;
        }
    return LosBlock::None;
}

LosResult LineOfSight::trace(const double observer_centre[3], const double other_centre[3], double other_half_height_cm,
                             bool other_is_pawn, bool world_static_only) const {
    LosResult result;
    if (!has_data()) return result;
    const auto f = filter(world_static_only);
    const double eye[3] = {observer_centre[0], observer_centre[1], observer_centre[2] + options_.eye_height_cm};
    result.first = segment(eye, other_centre, f, result.mesh);
    if (result.first == LosBlock::None) return result;
    // The retry to the top of Other's capsule, measured from the eye.
    const double dx = other_centre[0] - eye[0], dy = other_centre[1] - eye[1], dz = other_centre[2] - eye[2];
    const double limit = other_is_pawn ? options_.pawn_retry_cm : options_.capsule_retry_cm;
    if (dx * dx + dy * dy + dz * dz > limit * limit) {
        result.visible = false;
        return result;
    }
    const double top[3] = {other_centre[0], other_centre[1], other_centre[2] + std::max(0.0, other_half_height_cm)};
    result.retried = true;
    result.second = segment(eye, top, f, result.mesh);
    result.visible = result.second == LosBlock::None;
    return result;
}

bool LosCache::ask(const Key& key, Clock::time_point now, double tolerance_s, const std::function<bool()>& trace,
                   LosStats* stats) {
    if (stats) ++stats->tests;
    const auto tolerance = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(tolerance_s));
    auto it = rows_.find(key);
    bool visible;
    if (it != rows_.end() && it->second.at + tolerance > now) {
        visible = it->second.visible;
        if (stats) ++stats->cached;
    } else {
        const auto began = Clock::now();
        visible = trace();
        if (stats) {
            const double us = std::chrono::duration<double, std::micro>(Clock::now() - began).count();
            ++stats->traced;
            stats->trace_us += us;
            stats->max_trace_us = std::max(stats->max_trace_us, us);
        }
        if (it == rows_.end()) rows_.emplace(key, Row{now, visible});
        else it->second = Row{now, visible};
    }
    if (stats && !visible) ++stats->blocked;
    return visible;
}

size_t LosCache::sweep(Clock::time_point now, double tolerance_s) {
    const auto tolerance = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(tolerance_s));
    size_t dropped = 0;
    for (auto it = rows_.begin(); it != rows_.end();) {
        if (!(it->second.at + tolerance > now)) {
            it = rows_.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

void LosCache::forget(uint64_t party) {
    for (auto it = rows_.begin(); it != rows_.end();)
        it = it->first.observer == party || it->first.other == party ? rows_.erase(it) : std::next(it);
}

}  // namespace aoc::world
