// Holds the bodies moved out of cast_section_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/cast_section_catalog.h"

#include <cctype>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

std::chrono::milliseconds CastSectionCatalog::branch_verification_grace(
        bool capped_hold, bool has_target_location, bool is_ground_aoe) {
    if (capped_hold || has_target_location || is_ground_aoe) return std::chrono::milliseconds{0};
    return kBranchGrace;
}

CastSectionCatalog CastSectionCatalog::load(const std::filesystem::path& path) {
        CastSectionCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("abilities", nlohmann::json::array())) {
            const auto name = entry.value("ability", std::string{});
            if (name.empty()) continue;
            std::vector<float> steps;
            std::vector<float> exits;
            std::vector<float> loop_starts;
            std::vector<Montage> montages;
            // Whether any step's montage has a section that loops, and whether
            // any has an exit (`plays_once`).
            bool loops = false, exits_present = false;
            for (const auto& step : entry.value("steps", nlohmann::json::array()))
                for (const auto& section : step.value("sections", nlohmann::json::array())) {
                    auto label = section.value("name", std::string{});
                    for (auto& c : label) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (label.find("loop") != std::string::npos) loops = true;
                    if (label.rfind("exit", 0) == 0) exits_present = true;
                }
            if (!loops && exits_present) catalog.plays_once_.insert(name);
            for (const auto& step : entry.value("steps", nlohmann::json::array())) {
                // Where the ability's own anim branch starts its montage, as
                // the export resolved it. It used to be the third section by
                // index, which is right only for a montage that has exactly
                // three: `Mage_LightningStrike` has four and index two is
                // `CastLoopStart` -- the loop itself -- so the server kept
                // throwing the montage back into the loop it was meant to
                // leave. 257 of 423 looping montages disagree with the index.
                steps.push_back(step.value("resume", 0.0f));
                montages.push_back({step.value("montage", std::string{}),
                                    step.value("path", std::string{})});
                float exit_pos = 0.0f;
                for (const auto& section : step.value("sections", nlohmann::json::array())) {
                    auto label = section.value("name", std::string{});
                    for (auto& c : label) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (label.find("exit") != std::string::npos) {
                        exit_pos = section.value("at", 0.0f);
                        break;
                    }
                }
                if (exit_pos == 0.0f) {
                    for (const auto& section : step.value("sections", nlohmann::json::array())) {
                        auto label = section.value("name", std::string{});
                        for (auto& c : label) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (label.find("complete") != std::string::npos || label.find("release") != std::string::npos) {
                            exit_pos = section.value("at", 0.0f);
                            break;
                        }
                    }
                }
                exits.push_back(exit_pos);
                float loop_pos = 0.0f;
                for (const auto& section : step.value("sections", nlohmann::json::array())) {
                    auto label = section.value("name", std::string{});
                    for (auto& c : label) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (label.find("loop") != std::string::npos
                        && label.find("end") == std::string::npos
                        && label.find("complete") == std::string::npos) {
                        const float at = section.value("at", 0.0f);
                        if (at > 0.0f && (loop_pos == 0.0f || at < loop_pos)) loop_pos = at;
                    }
                }
                loop_starts.push_back(loop_pos);
            }
            if (!steps.empty()) {
                catalog.resume_[name] = std::move(steps);
                catalog.montages_[name] = std::move(montages);
                catalog.exit_[name] = std::move(exits);
                catalog.loop_start_[name] = std::move(loop_starts);
            }
        }
        return catalog;
}

float CastSectionCatalog::resume_at(std::string_view ability, int step) const {
        const auto it = resume_.find(std::string(ability));
        if (it == resume_.end() || it->second.empty()) return 0.0f;
        const auto index = step > 0 && static_cast<size_t>(step) < it->second.size()
                         ? static_cast<size_t>(step) : 0;
        return it->second[index];
}

float CastSectionCatalog::exit_at(std::string_view ability, int step) const {
        const auto it = exit_.find(std::string(ability));
        if (it != exit_.end() && !it->second.empty()) {
            const auto index = step > 0 && static_cast<size_t>(step) < it->second.size()
                             ? static_cast<size_t>(step) : 0;
            if (it->second[index] > 0.0f) return it->second[index];
        }
        return resume_at(ability, step);
}

bool CastSectionCatalog::has_loop_section_before(std::string_view ability, int step, float notify_at) const {
        if (!(notify_at > 0.0f)) return false;
        const auto it = loop_start_.find(std::string(ability));
        if (it == loop_start_.end() || it->second.empty()) return false;
        const auto index = step > 0 && static_cast<size_t>(step) < it->second.size()
                         ? static_cast<size_t>(step) : 0;
        const float loop_at = it->second[index];
        return loop_at > 0.0f && loop_at < notify_at;
}

void CastSectionCatalog::add_montage_paths(const std::filesystem::path& file) {
        std::ifstream input(file);
        if (!input) return;
        nlohmann::json document;
        try { input >> document; } catch (const std::exception&) { return; }
        if (!document.is_object() || !document.contains("abilities")) return;
        for (const auto& row : document.at("abilities")) {
            const auto ability = row.value("ability", std::string{});
            const auto name = row.value("montage", std::string{});
            const auto path = row.value("path", std::string{});
            if (ability.empty() || name.empty() || path.empty()) continue;
            // The sections win where they exist: they carry resume points and
            // per-step montages, and this carries one montage and no more.
            // An ability already seen from THIS file's own earlier rows is
            // not that case -- it is this ability's next step, appended, not
            // replaced (a weapon combo's swing names one row per step: this
            // used to overwrite down to the last row read, which happened to
            // be step 0 again for every build, so step 1+ was never kept).
            if (montages_.count(ability) && !fallback_only_.count(ability)) continue;
            auto& steps = montages_[ability];
            if (steps.empty()) ++fallbacks_;
            steps.push_back(Montage{name, path});
            fallback_only_.insert(ability);
        }
}

CastSectionCatalog::Montage CastSectionCatalog::montage(std::string_view ability, int step) const {
        const auto it = montages_.find(std::string(ability));
        if (it == montages_.end() || it->second.empty()) return {};
        const auto index = step > 0 && static_cast<size_t>(step) < it->second.size()
                         ? static_cast<size_t>(step) : 0;
        return it->second[index];
}

}  // namespace aoc::abilities
