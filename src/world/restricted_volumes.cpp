// world/restricted_volumes.cpp -- see restricted_volumes.h.
#include "world/restricted_volumes.h"

#include "net/character/character_position.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

namespace aoc::world {

namespace {

constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;

/// `point` in the box's own frame: relative to its centre, turned back by its yaw about the vertical.
std::array<double, 3> local(const RestrictedVolume& volume, const std::array<double, 3>& point) {
    const double yaw = volume.yaw_deg * kRadiansPerDegree;
    const double dx = point[0] - volume.center_cm[0], dy = point[1] - volume.center_cm[1];
    const double c = std::cos(yaw), s = std::sin(yaw);
    return {dx * c + dy * s, -dx * s + dy * c, point[2] - volume.center_cm[2]};
}

std::array<double, 3> read_triple(const nlohmann::json& row, const char* field, const std::string& id) {
    const auto& list = row.at(field);
    if (!list.is_array() || list.size() != 3) throw std::runtime_error(id + ": " + field + " is not three numbers");
    std::array<double, 3> out{};
    for (size_t i = 0; i < 3; ++i) {
        out[i] = list[i].get<double>();
        if (!std::isfinite(out[i])) throw std::runtime_error(id + ": " + field + " holds a number that is not finite");
    }
    return out;
}

} // namespace

bool RestrictedVolume::contains(const std::array<double, 3>& point) const {
    const auto p = local(*this, point);
    return std::abs(p[0]) <= half_extent_cm[0] && std::abs(p[1]) <= half_extent_cm[1] && std::abs(p[2]) <= half_extent_cm[2];
}

bool RestrictedVolume::crossed_by(const std::array<double, 3>& from, const std::array<double, 3>& to) const {
    // The slab test, in the box's frame: the span of t in [0, 1] on which the segment is inside each pair of faces,
    // and whether those spans share a t.
    const auto a = local(*this, from);
    const auto b = local(*this, to);
    double t_in = 0.0, t_out = 1.0;
    for (size_t axis = 0; axis < 3; ++axis) {
        const double d = b[axis] - a[axis];
        const double h = half_extent_cm[axis];
        if (d == 0.0) {
            if (std::abs(a[axis]) > h) return false;   // parallel to the faces and outside them
            continue;
        }
        double t0 = (-h - a[axis]) / d, t1 = (h - a[axis]) / d;
        if (t0 > t1) std::swap(t0, t1);
        t_in = (std::max)(t_in, t0);
        t_out = (std::min)(t_out, t1);
        if (t_in > t_out) return false;
    }
    return true;
}

RestrictedVolumes RestrictedVolumes::from_json(const nlohmann::json& doc) {
    if (doc.at("schema_version").get<int>() != kSchemaVersion)
        throw std::runtime_error("restricted volumes: schema_version is not " + std::to_string(kSchemaVersion));
    const auto& rows = doc.at("volumes");
    if (!rows.is_array()) throw std::runtime_error("restricted volumes: volumes is not an array");
    if (rows.size() > kLimit) throw std::runtime_error("restricted volumes: more than " + std::to_string(kLimit) + " volumes");
    RestrictedVolumes out;
    std::set<std::string> seen;
    for (const auto& row : rows) {
        RestrictedVolume volume;
        volume.id = row.at("id").get<std::string>();
        if (volume.id.empty()) throw std::runtime_error("restricted volumes: a volume has no id");
        if (!seen.insert(volume.id).second) throw std::runtime_error(volume.id + ": the id is used twice");
        volume.center_cm = read_triple(row, "center_cm", volume.id);
        volume.half_extent_cm = read_triple(row, "half_extent_cm", volume.id);
        // The world is the one a client's reported place must lie within (valid_character_position, 1e7 cm an axis); `read_triple` has
        // already refused a number that is not finite.
        if (!aoc::net::valid_character_position(volume.center_cm))
            throw std::runtime_error(volume.id + ": the centre lies outside the world");
        for (size_t i = 0; i < 3; ++i)
            if (!(volume.half_extent_cm[i] > 0.0))
                throw std::runtime_error(volume.id + ": a half size is not above 0 and within the world");
        if (!aoc::net::valid_character_position(volume.half_extent_cm))
            throw std::runtime_error(volume.id + ": a half size is not above 0 and within the world");
        volume.yaw_deg = row.value("yaw_deg", 0.0);
        if (!std::isfinite(volume.yaw_deg)) throw std::runtime_error(volume.id + ": yaw_deg is not finite");
        out.volumes_.push_back(std::move(volume));
    }
    return out;
}

RestrictedVolumes RestrictedVolumes::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read restricted volumes " + path.string());
    return from_json(nlohmann::json::parse(input));
}

const RestrictedVolume* RestrictedVolumes::refuses(const std::array<double, 3>& from, const std::array<double, 3>& to) const {
    for (const auto& volume : volumes_) {
        if (volume.contains(from)) continue;   // already inside (a login, a teleport): the way out stays open
        if (volume.crossed_by(from, to)) return &volume;
    }
    return nullptr;
}

const RestrictedVolume* RestrictedVolumes::refuses_arrival(const std::array<double, 3>& to) const {
    for (const auto& volume : volumes_)
        if (volume.contains(to)) return &volume;
    return nullptr;
}

} // namespace aoc::world
