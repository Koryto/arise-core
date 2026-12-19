#include "features/players/data/env_hit_volumes.h"

#include <cmath>
#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace aoc::players {

namespace {

std::array<double, 3> vector3(const nlohmann::json& v, const char* what, size_t row) {
    if (!v.is_array() || v.size() != 3)
        throw std::runtime_error("volume " + std::to_string(row) + ": " + what + " is not three numbers");
    std::array<double, 3> out{};
    for (size_t i = 0; i < 3; ++i) {
        if (!v[i].is_number() || !std::isfinite(v[i].get<double>()))
            throw std::runtime_error("volume " + std::to_string(row) + ": " + what + " is not finite");
        out[i] = v[i].get<double>();
    }
    return out;
}

double length(const std::array<double, 3>& a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }

}  // namespace

bool EnvHitVolume::touches(const std::array<double, 3>& p, double radius_cm, double half_height_cm) const {
    const double d[3] = {p[0] - center[0], p[1] - center[1], p[2] - center[2]};
    for (int i = 0; i < 3; ++i) {
        const double len = length(axes[i]);
        // How far along the box's own axis the centre lies, in cm, against the axis's half size in cm.
        const double along = (axes[i][0] * d[0] + axes[i][1] * d[1] + axes[i][2] * d[2]) / len;
        if (std::abs(along) > len * extent[i] + (i == 2 ? half_height_cm : radius_cm)) return false;
    }
    return true;
}

EnvHitVolumes EnvHitVolumes::parse(const nlohmann::json& document) {
    if (!document.is_object() || document.value("format", std::string()) != "aoc-env-hit/1")
        throw std::runtime_error("not a tools/pak --env-hit file (no \"format\": \"aoc-env-hit/1\")");
    const auto rows = document.find("volumes");
    if (rows == document.end() || !rows->is_array() || rows->empty()) throw std::runtime_error("no volumes");
    EnvHitVolumes out;
    for (size_t row = 0; row < rows->size(); ++row) {
        const auto& v = (*rows)[row];
        EnvHitVolume volume;
        volume.name = v.value("name", std::string());
        try {
            volume.hit = std::stoull(v.value("hit", std::string()), nullptr, 0);
        } catch (const std::exception&) {
            throw std::runtime_error("volume " + std::to_string(row) + " names no hit");
        }
        // TickInterval unsaved is the class default's 2.0 (Default__Env_Hit_Volume_C); the generator writes it where read.
        if (const auto tick = v.find("tick_s"); tick != v.end() && !tick->is_null()) volume.tick_s = tick->get<double>();
        if (!(volume.tick_s > 0) || !std::isfinite(volume.tick_s))
            throw std::runtime_error("volume " + std::to_string(row) + ": tick_s is not a positive number");
        volume.center = vector3(v.at("center"), "center", row);
        volume.extent = vector3(v.at("extent"), "extent", row);
        const auto& axes = v.at("axes");
        if (!axes.is_array() || axes.size() != 3) throw std::runtime_error("volume " + std::to_string(row) + ": axes");
        for (size_t i = 0; i < 3; ++i) {
            volume.axes[i] = vector3(axes[i], "an axis", row);
            if (!(volume.extent[i] > 0) || !(length(volume.axes[i]) > 0))
                throw std::runtime_error("volume " + std::to_string(row) + " has an empty axis or extent");
        }
        out.volumes_.push_back(std::move(volume));
    }
    out.clocks_.assign(out.volumes_.size(), 0.0);
    return out;
}

EnvHitVolumes EnvHitVolumes::load(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error(path.string() + " is missing");
    const auto document = nlohmann::json::parse(input, nullptr, false);
    if (document.is_discarded()) throw std::runtime_error(path.string() + " is not JSON");
    try {
        return parse(document);
    } catch (const std::exception& error) {
        throw std::runtime_error(path.string() + ": " + error.what());
    }
}

void EnvHitVolumes::tick(double dt, const std::function<void(const EnvHitVolume&)>& fire) {
    if (!(dt > 0) || !std::isfinite(dt)) return;
    for (size_t i = 0; i < volumes_.size(); ++i) {
        clocks_[i] += dt;
        if (clocks_[i] < volumes_[i].tick_s) continue;
        clocks_[i] -= volumes_[i].tick_s;
        fire(volumes_[i]);
    }
}

}  // namespace aoc::players
