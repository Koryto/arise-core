// Holds the bodies moved out of gathering_tuning.h.
// The header's own file comment explains the thing.
#include "world/gathering/gathering_tuning.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {

namespace {
constexpr double kCmPerMetre = 100.0;  // the config names metres, the world is in centimetres
constexpr double kSecondsPerMinute = 60.0;  // the config names minutes, the clock counts seconds
// The most a band's `spread` can be. N nodes over a place of side L at the spacing s = spread x L / sqrt(N) each exclude a
// disc of radius s / 2 (two nodes are s apart at the least). Random sequential placement of discs jams at an area coverage
// of about 0.547 (J. Feder, "Random sequential adsorption", J. Theor. Biol. 87 (1980) 237-254; a simulation
// of discs in a periodic box, 1, 4 and 12 million attempts, reached 0.526, 0.536 and 0.539 and extrapolates (as 1/sqrt of
// the attempts) to 0.547), so a place takes at most 0.547 x L^2 / (pi s^2 / 4) nodes. That
// equals N at spread = sqrt(4 x 0.547 / pi) = 0.8346; above it the band cannot be stood by random placement even on
// evenly usable ground. Rounded down.
constexpr double kMostSpread = DynamicGathering::kMostSpread;
// The most `other_kind_spread` can be: the cross distance is a share of the larger same-kind spacing, so it also bounds the
// cells `DynamicGatheringNodes::too_close` reads (a cross distance over the spacing would keep two kinds farther apart than
// a kind keeps itself).
constexpr double kMostOtherKindSpread = 1.0;

/// A spread factor read from `section[key]`: missing or 0 is 0 (none), a negative one warns and is 0, one over `most`
/// warns and is `most`.
double read_spread(const nlohmann::json& section, const char* key, const std::string& name, double most) {
    const double spread = section.value(key, 0.0);
    if (spread < 0.0) {
        spdlog::warn("[Tuning] gathering: dynamic_gathering {} has a negative {} -- none", name, key);
        return 0.0;
    }
    if (spread > most) {
        spdlog::warn("[Tuning] gathering: dynamic_gathering {} has a {} over {} -- {}", name, key, most, most);
        return most;
    }
    return spread;
}
}  // namespace

GatheringTuning GatheringTuning::load(const std::filesystem::path& path) {
    GatheringTuning tuning;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return tuning;
    try {
        std::ifstream stream(path);
        if (!stream) return tuning;
        nlohmann::json document;
        stream >> document;
        const auto floor_section = document.value("rarity_quality_floor", nlohmann::json::object());
        tuning.rarity_quality_floor.enabled = floor_section.value("enabled", false);
        const auto floors_section = floor_section.value("floors", nlohmann::json::object());
        for (const auto& [key, value] : floors_section.items()) {
            if (!value.is_number_integer() && !value.is_number_unsigned()) continue;
            try {
                const auto rarity = static_cast<std::uint8_t>(std::stoul(key));
                tuning.rarity_quality_floor.floors[rarity] = value.get<std::uint32_t>();
            } catch (const std::exception&) { continue; }
        }
        const auto scale_section = document.value("rare_spawn_quota_scale", nlohmann::json::object());
        tuning.rare_spawn_quota_scale.enabled = scale_section.value("enabled", false);
        tuning.rare_spawn_quota_scale.scale = scale_section.value("scale", 1.0);
        const auto bonus_section = document.value("node_level_spawn_bonus", nlohmann::json::object());
        tuning.node_level_spawn_bonus.enabled = bonus_section.value("enabled", false);
        const auto top_section = bonus_section.value("at_metropolis", nlohmann::json::object());
        for (const auto& [key, value] : top_section.items()) {
            if (!value.is_number()) continue;
            try {
                const auto tier = static_cast<std::uint8_t>(std::stoul(key));
                tuning.node_level_spawn_bonus.at_metropolis[tier] = value.get<double>();
            } catch (const std::exception&) { continue; }
        }
        const auto spread_section = document.value("dynamic_gathering", nlohmann::json::object());
        tuning.dynamic_gathering.enabled = spread_section.value("enabled", false);
        tuning.dynamic_gathering.place_cm = spread_section.value("place_m", 0.0) * kCmPerMetre;
        tuning.dynamic_gathering.other_kind_spread = read_spread(spread_section, "other_kind_spread", "", kMostOtherKindSpread);
        // A band: a max of at least 1 and a min not over it.
        const auto read_band = [](const std::string& name, const nlohmann::json& band) -> std::optional<DynamicGathering::Band> {
            const int min = band.value("min", 0), max = band.value("max", 0);
            if (max < 1 || min < 0 || min > max) {
                spdlog::warn("[Tuning] gathering: dynamic_gathering {} needs a max >= 1 and a min from 0 to it -- left out", name);
                return std::nullopt;
            }
            return DynamicGathering::Band{static_cast<std::size_t>(min), static_cast<std::size_t>(max),
                                          read_spread(band, "spread", name, kMostSpread), band.contains("spread")};
        };
        const auto tiers_section = spread_section.value("tiers", nlohmann::json::object());
        for (const auto& [key, band] : tiers_section.items()) {
            int tier = 0;
            try { tier = std::stoi(key); } catch (const std::exception&) {}
            if (tier < 1 || tier > 255) {
                spdlog::warn("[Tuning] gathering: dynamic_gathering tier \"{}\" is no tier from 1 -- left out", key);
                continue;
            }
            if (const auto read = read_band("tier " + key, band))
                tuning.dynamic_gathering.tiers[static_cast<std::uint8_t>(tier)] = *read;
        }
        const auto kinds_section = spread_section.value("kinds", nlohmann::json::object());
        for (const auto& [kind, band] : kinds_section.items())
            if (const auto read = read_band(kind, band)) tuning.dynamic_gathering.kinds[kind] = *read;
        if (const auto block = spread_section.value("vacated_block", nlohmann::json::object()); block.is_object()) {
            const double radius_m = block.value("radius_m", 0.0), minutes = block.value("minutes", 0.0);
            if (radius_m < 0.0 || minutes < 0.0)
                spdlog::warn("[Tuning] gathering: dynamic_gathering vacated_block has a negative radius_m or minutes -- off");
            else {
                tuning.dynamic_gathering.vacated_block.radius_cm = radius_m * kCmPerMetre;
                tuning.dynamic_gathering.vacated_block.seconds = minutes * kSecondsPerMinute;
            }
        }
        if (tuning.dynamic_gathering.enabled && tuning.dynamic_gathering.place_cm <= 0.0) {
            spdlog::warn("[Tuning] gathering: dynamic_gathering needs place_m > 0 -- off");
            tuning.dynamic_gathering.enabled = false;
        }
        const auto ground_section = document.value("node_foliage_off_ground", nlohmann::json::object());
        tuning.node_foliage_off_ground.enabled = ground_section.value("enabled", false);
        tuning.node_foliage_off_ground.tolerance_cm = ground_section.value("tolerance_cm", 0.0);
        if (tuning.node_foliage_off_ground.enabled && tuning.node_foliage_off_ground.tolerance_cm <= 0.0) {
            spdlog::warn("[Tuning] gathering: node_foliage_off_ground needs tolerance_cm > 0 -- off");
            tuning.node_foliage_off_ground.enabled = false;
        }
        tuning.hunting_mix.enabled = document.value("hunting_mix", nlohmann::json::object()).value("enabled", false);
    } catch (const std::exception& ex) {
        spdlog::warn("[Tuning] gathering: cannot read {}: {} -- retail behaviour", path.string(), ex.what());
        return GatheringTuning{};
    }
    // Parsed but off is still retail: nothing to name as a deviation.
    if (tuning.is_retail()) return tuning;
    if (tuning.rarity_quality_floor.enabled)
        spdlog::info("[Tuning] gathering: rarity_quality_floor ON ({})", path.string());
    if (tuning.rare_spawn_quota_scale.enabled)
        spdlog::info("[Tuning] gathering: rare_spawn_quota_scale ON, scale={:.3f} ({})",
                    tuning.rare_spawn_quota_scale.scale, path.string());
    if (tuning.node_level_spawn_bonus.enabled)
        spdlog::info("[Tuning] gathering: node_level_spawn_bonus ON for {} resource tier(s) ({})",
                    tuning.node_level_spawn_bonus.at_metropolis.size(), path.string());
    if (tuning.dynamic_gathering.enabled) {
        const auto& dg = tuning.dynamic_gathering;
        std::string spreads;  // "T2 0.2, T3 0.2": the tiers and kinds whose band carries a spread
        for (const auto& [tier, band] : dg.tiers)
            if (band.spread > 0.0) spreads += fmt::format("{}T{} {}", spreads.empty() ? "" : ", ", tier, band.spread);
        for (const auto& [kind, band] : dg.kinds)  // a named kind that names a spread, 0 (exempt) included
            if (band.has_spread) spreads += fmt::format("{}{} {}", spreads.empty() ? "" : ", ", kind, band.spread);
        spdlog::info("[Tuning] gathering: dynamic_gathering ON, places of {:.0f} m, {} tier(s), {} kind(s) named, spacing spread: {}, other kinds {}, "
                     "vacated spot block: {} ({})",
                     dg.place_cm / kCmPerMetre, dg.tiers.size(), dg.kinds.size(), spreads.empty() ? "none" : spreads,
                     dg.other_kind_spread,
                     dg.vacated_block.on() ? fmt::format("{:.0f} m (at least the kind's spacing) for {:.0f} min", dg.vacated_block.radius_cm / kCmPerMetre,
                                                         dg.vacated_block.seconds / kSecondsPerMinute)
                                           : std::string("off"),
                     path.string());
    }
    if (tuning.node_foliage_off_ground.enabled)
        spdlog::info("[Tuning] gathering: node_foliage_off_ground ON, a settlement plant more than {:.0f} cm off its "
                     "town's ground is suppressed ({})", tuning.node_foliage_off_ground.tolerance_cm, path.string());
    if (tuning.hunting_mix.enabled)
        spdlog::info("[Tuning] gathering: hunting_mix ON, every point of a species with a huntable variant draws "
                     "between the two ({})", path.string());
    return tuning;
}

std::string DynamicGathering::kind_of(const std::string& spawner_name) {
    for (const char* size : {"_Large", "_Medium", "_Small"}) {
        const std::string suffix(size);
        if (spawner_name.size() > suffix.size() &&
            spawner_name.compare(spawner_name.size() - suffix.size(), suffix.size(), suffix) == 0)
            return spawner_name.substr(0, spawner_name.size() - suffix.size());
    }
    return spawner_name;
}

const DynamicGathering::Band* DynamicGathering::band_for(const std::string& spawner_name, std::uint8_t tier) const {
    if (!enabled) return nullptr;
    if (const auto it = kinds.find(kind_of(spawner_name)); it != kinds.end()) return &it->second;
    const auto it = tiers.find(tier);
    return it != tiers.end() ? &it->second : nullptr;
}

double DynamicGathering::spread_of(const std::string& spawner_name, std::uint8_t tier) const {
    const auto* band = band_for(spawner_name, tier);
    if (!band) return 0.0;
    if (band->has_spread) return band->spread;
    const auto it = tiers.find(tier);
    return it == tiers.end() ? 0.0 : it->second.spread;
}

std::optional<DynamicGathering::Band> DynamicGathering::live_band(const std::string& kind, std::uint8_t tier, const BandOverride* over,
                                                                  double tier_factor) const {
    const auto* base = band_for(kind, tier);
    if (!base) return std::nullopt;
    // A node count is a whole number far under what a place holds; the cap keeps a typo (1e300) from overflowing the cast.
    static constexpr double kMostNodes = 1.0e6;
    const auto whole = [](double count) { return static_cast<std::size_t>(std::llround(std::clamp(count, 0.0, kMostNodes))); };
    const double factor = std::isfinite(tier_factor) && tier_factor >= 0.0 ? tier_factor : 1.0;
    const double min = over && over->min ? *over->min : static_cast<double>(base->min);
    const double max = over && over->max ? *over->max : static_cast<double>(base->max);
    Band out = *base;
    out.min = whole(min * factor);
    out.max = std::max(whole(max * factor), out.min);
    out.spread = std::clamp(over && over->spread ? *over->spread : spread_of(kind, tier), 0.0, kMostSpread);
    out.has_spread = true;
    return out;
}

bool NodeLevelSpawnBonus::applies_to(std::uint8_t tier) const {
    if (!enabled) return false;
    const auto it = at_metropolis.find(tier);
    return it != at_metropolis.end() && it->second != 1.0;
}

std::array<double, kNodeLevelCount> NodeLevelSpawnBonus::multipliers(std::uint8_t tier) const {
    std::array<double, kNodeLevelCount> out;
    out.fill(1.0);
    if (!applies_to(tier)) return out;
    const double rise = at_metropolis.at(tier) - 1.0;
    const auto top = static_cast<double>(out.size() - 1);
    for (std::size_t level = 0; level < out.size(); ++level)
        out[level] = std::max(0.0, 1.0 + rise * static_cast<double>(level) / top);
    return out;
}

void GatheringTuning::raise_quality(std::uint32_t& quality, std::uint8_t gatherable_actor_rarity, bool planted) const {
    if (!planted && !rarity_quality_floor.enabled) return;  // a planted plant's floor does not wait for the switch (gathering_tuning.h)
    const auto floor = rarity_quality_floor.floors.find(gatherable_actor_rarity);
    if (floor != rarity_quality_floor.floors.end() && quality < floor->second) quality = floor->second;
}

}  // namespace aoc::world
