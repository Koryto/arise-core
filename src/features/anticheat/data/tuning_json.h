#pragma once
// How a section of config/anticheat.json is read: a value of the wrong shape is its default with one warning. Shared by the core's loader (anticheat_tuning.cpp) and
// the detection module's (module.h `load_tuning`), which reads its own keys of the same file. Header-only.
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "features/anticheat/data/move_judge.h"

namespace aoc::anticheat::tuning_json {

/// `section[key]` when it is a number above zero; otherwise `fallback`, with one warning when the key was there.
inline double positive(const nlohmann::json& section, const char* name, const char* key, double fallback) {
    const auto it = section.find(key);
    if (it == section.end()) return fallback;
    if (it->is_number() && it->get<double>() > 0) return it->get<double>();
    spdlog::warn("[Tuning] anticheat: {}.{} must be a number above zero; using {}", name, key, fallback);
    return fallback;
}

inline bool flag(const nlohmann::json& section, const char* name, const char* key, bool fallback) {
    const auto it = section.find(key);
    if (it == section.end()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    spdlog::warn("[Tuning] anticheat: {}.{} must be true or false; using {}", name, key, fallback);
    return fallback;
}

/// `section[key]` as off|log|correct; anything else is `fallback` with one warning.
inline MoveMode mode(const nlohmann::json& section, const char* name, const char* key, MoveMode fallback) {
    const auto it = section.find(key);
    if (it == section.end()) return fallback;
    if (it->is_string()) {
        const auto text = it->get<std::string>();
        if (text == "off") return MoveMode::off;
        if (text == "log") return MoveMode::log;
        if (text == "correct") return MoveMode::correct;
    }
    spdlog::warn("[Tuning] anticheat: {}.{} must be \"off\", \"log\" or \"correct\"; using the default", name, key);
    return fallback;
}

/// How a mode is written in the file and in the loaders' log lines.
inline const char* mode_name(MoveMode m) { return m == MoveMode::off ? "off" : m == MoveMode::correct ? "correct" : "log"; }

inline nlohmann::json object(const nlohmann::json& document, const char* name) {
    const auto it = document.find(name);
    return it != document.end() && it->is_object() ? *it : nlohmann::json::object();
}

}  // namespace aoc::anticheat::tuning_json
