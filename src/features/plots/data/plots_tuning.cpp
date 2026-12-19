#include "features/plots/data/plots_tuning.h"

#include <fstream>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {

PlotsTuning PlotsTuning::load(const std::filesystem::path& path) {
    PlotsTuning tuning;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return tuning;
    try {
        std::ifstream stream(path);
        if (!stream) return tuning;
        nlohmann::json document;
        stream >> document;
        const auto section = document.value("phase_duration_scale", nlohmann::json::object());
        tuning.phase_duration_scale_enabled = section.value("enabled", false);
        tuning.phase_duration_scale = section.value("scale", 1.0);
        tuning.contribution_from_backpack =
            document.value("contribution_from_backpack", nlohmann::json::object()).value("enabled", false);
    } catch (const std::exception& ex) {
        spdlog::warn("[Tuning] plots: cannot read {}: {} -- retail behaviour", path.string(), ex.what());
        return PlotsTuning{};
    }
    if (tuning.phase_duration_scale_enabled)
        spdlog::info("[Tuning] plots: phase_duration_scale ON, scale={:.3f} ({})", tuning.phase_duration_scale,
                     path.string());
    if (tuning.contribution_from_backpack)
        spdlog::info("[Tuning] plots: contribution_from_backpack ON -- crates are taken from the backpack ({})", path.string());
    return tuning;
}

}  // namespace aoc::world
