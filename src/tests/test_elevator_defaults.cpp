#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/elevator_catalog.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::world::ElevatorSettings;

const std::filesystem::path kRoot = AOC_REPO_ROOT;

bool near(double a, double b, double within = 1e-3) { return std::abs(a - b) <= within; }

nlohmann::json read(const std::filesystem::path& path) {
    std::ifstream input(path);
    CHECK(input.good(), "a shipped file is missing");
    return nlohmann::json::parse(input);
}

}  // namespace

int main() {
    const auto path = kRoot / "config" / "elevators.json";
    const auto shipped = read(path);
    CHECK(shipped.is_object() && shipped.contains("enabled"),
          "config/elevators.json must explicitly contain enabled");
    CHECK(shipped.at("enabled").is_boolean(), "the shipped enabled value must be a JSON boolean");
    CHECK(shipped.at("enabled").get<bool>(), "config/elevators.json must ship with enabled: true");

    std::vector<std::string> warnings;
    bool missing = true;
    const auto settings = ElevatorSettings::load(path, &warnings, &missing);
    CHECK(!missing && warnings.empty(), "config/elevators.json is missing or says something wrong");
    CHECK(settings.enabled, "the shipped settings must enable the lifts");
    CHECK(settings.all_shafts, "all_shafts must ship on: every Dunzenkell lift runs, as retail's do (#828)");
    CHECK(settings.gates && settings.platform && settings.ride, "gates, platform and ride must remain on as shipped");
    CHECK(near(settings.update_hz, 20) && near(settings.radius_cm, 0),
          "the shipped update_hz and radius_cm must remain 20 and 0");
    CHECK(!settings.client_cycle, "the client-cycle experiment must remain off as shipped");

    auto opt_out = shipped;
    opt_out["enabled"] = false;
    warnings.clear();
    const auto off = ElevatorSettings::from_json(opt_out, &warnings);
    CHECK(warnings.empty() && !off.enabled, "explicit enabled: false must still opt out without warnings");
    CHECK(off.all_shafts && off.gates && off.platform && off.ride && near(off.update_hz, 20) &&
              near(off.radius_cm, 0) && !off.client_cycle,
          "opting out must not change the companion settings");

    std::printf("test_elevator_defaults: all passed\n");
    return 0;
}
