#pragma once
// The time of day's switches, config/world-time.json (docs/time-of-day.md). An absent file is the defaults, and the
// defaults are what the server did before the world clock existed: one ClientSetTime(now, now) per login and the
// client's own rates from there. A value of the wrong kind keeps its default and is said once (`warnings`).
#include "world/world_time.h"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

struct WorldTimeSettings {
    /// On: the server's world clock is every client's game time, stated at login and again every
    /// `resend_seconds`, with its scalars replicated. Off: the client's own clock (a GM's `!time` still turns
    /// the world clock on until the server stops).
    bool enabled = false;
    /// The hour the world clock is set to when it is built, and again whenever this value in the file changes;
    /// null keeps the clock's own (00:00 of day 1157 advanced by the synchronized clock).
    std::optional<double> start_hour;
    /// The sky held still: GameTimeScalar 0. Cooldowns and every other timer run on.
    bool frozen = false;
    double scalar = 6.0;          // game seconds per real second by day: retail's, and the client's compiled default
    double night_scalar = 1.5;    // the further factor from 18:00 to 06:00
    double resend_seconds = 10.0; // retail's ClientSetTime every ~10.03 s; 0: only at login and on a change

    TimeRates rates() const {
        TimeRates rates;
        rates.scalar = scalar;
        rates.night_scalar = night_scalar;
        return rates;
    }
    /// Real minutes the day (06:00-18:00) and the night (18:00-06:00) take at these rates: retail's 120 and 80.
    double day_minutes() const { return time_of_day::day_game_seconds() / scalar / 60.0; }
    double night_minutes() const { return time_of_day::night_game_seconds() / (scalar * night_scalar) / 60.0; }

    static WorldTimeSettings from_json(const nlohmann::json& d, std::vector<std::string>* warnings = nullptr) {
        WorldTimeSettings s;
        const auto warn = [&](const std::string& key, const char* kind) {
            if (warnings) warnings->push_back(key + " is not " + kind + "; its default stays");
        };
        const auto flag = [&](const char* key, bool& into) {
            const auto it = d.find(key);
            if (it == d.end()) return;
            if (it->is_boolean()) into = it->get<bool>(); else warn(key, "true or false");
        };
        const auto number = [&](const char* key, double& into, double low, double high, const char* kind) {
            const auto it = d.find(key);
            if (it == d.end()) return;
            if (it->is_number() && it->get<double>() >= low && it->get<double>() <= high) into = it->get<double>();
            else warn(key, kind);
        };
        if (!d.is_object()) {
            if (warnings) warnings->push_back("the file is not a JSON object; every default stays");
            return s;
        }
        flag("enabled", s.enabled);
        if (const auto it = d.find("start_hour"); it != d.end() && !it->is_null()) {
            if (it->is_number() && it->get<double>() >= 0.0 && it->get<double>() <= 24.0)
                s.start_hour = std::fmod(it->get<double>(), 24.0);
            else if (it->is_string() && time_of_day::parse_hour(it->get<std::string>()))
                s.start_hour = time_of_day::parse_hour(it->get<std::string>());
            else
                warn("start_hour", "null, an hour 0-24, \"h:mm\" or a name such as \"noon\"");
        }
        flag("frozen", s.frozen);
        number("scalar", s.scalar, 0.001, 1000.0, "a number from 0.001 to 1000 (freeze with \"frozen\")");
        number("night_scalar", s.night_scalar, 0.01, 100.0, "a number from 0.01 to 100");
        number("resend_seconds", s.resend_seconds, 0.0, 3600.0, "a number of seconds from 0 to 3600");
        // The cycle as lengths, which win over the scalars they imply (a note says so when both are given).
        if (const auto it = d.find("day_minutes"); it != d.end()) {
            const double default_night_rate = WorldTimeSettings{}.scalar * WorldTimeSettings{}.night_scalar;
            const double rate = it->is_number() && it->get<double>() > 0.0
                                    ? time_of_day::day_game_seconds() / (it->get<double>() * 60.0) : 0.0;
            if (rate >= 0.001 && rate <= 1000.0) {
                if (warnings && d.contains("scalar")) warnings->push_back("scalar is ignored: day_minutes is given");
                s.scalar = rate;
                if (!d.contains("night_scalar")) {
                    const double preserved = default_night_rate / s.scalar;
                    if (preserved >= 0.01 && preserved <= 100.0) s.night_scalar = preserved;
                }
            } else {
                warn("day_minutes", "real minutes from 0.72 to 720000 for the 12 game hours of day");
            }
        }
        if (const auto it = d.find("night_minutes"); it != d.end()) {
            // The night runs at scalar x night_scalar, so its length fixes the factor against the day's rate.
            const double rate = it->is_number() && it->get<double>() > 0.0
                                    ? time_of_day::night_game_seconds() / (it->get<double>() * 60.0) : 0.0;
            const double factor = rate / s.scalar;
            if (factor >= 0.01 && factor <= 100.0) {
                if (warnings && d.contains("night_scalar")) warnings->push_back("night_scalar is ignored: night_minutes is given");
                s.night_scalar = factor;
            } else {
                warn("night_minutes", "real minutes putting the night's rate within 0.01 to 100 times the day's");
            }
        }
        return s;
    }

    static WorldTimeSettings load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                                  bool* missing = nullptr) {
        std::ifstream input(path);
        if (missing) *missing = !input;
        if (!input) return {};
        return from_json(nlohmann::json::parse(input), warnings);
    }
};

}  // namespace aoc::world
