#include "features/freeholds/data/freehold_upkeep_settings.h"

#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/chrono.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace aoc::freeholds {

namespace {

bool read_int32(const nlohmann::json& obj, const char* key, int32_t& out, int32_t min_val, std::string* error) {
    if (!obj.contains(key)) return true;
    const auto& v = obj.at(key);
    if (!v.is_number_integer()) {
        if (error) *error = std::string("upkeep.") + key + " must be an integer";
        return false;
    }
    const int64_t raw = v.get<int64_t>();
    if (raw < min_val || raw > std::numeric_limits<int32_t>::max()) {
        if (error) *error = fmt::format("upkeep.{} must be >= {}", key, min_val);
        return false;
    }
    out = static_cast<int32_t>(raw);
    return true;
}

bool read_gold(const nlohmann::json& obj, const char* key, int64_t& out, std::string* error) {
    if (!obj.contains(key)) return true;
    const auto& v = obj.at(key);
    if (!v.is_number_integer()) {
        if (error) *error = std::string("upkeep.") + key + " must be an integer";
        return false;
    }
    const int64_t raw = v.get<int64_t>();
    constexpr int64_t kMaxGold = std::numeric_limits<int64_t>::max() / (FreeholdUpkeepSettings::kCopperPerGold * 10);
    if (raw < 0 || raw > kMaxGold) {
        if (error) *error = fmt::format("upkeep.{} must be between 0 and {}", key, kMaxGold);
        return false;
    }
    out = raw;
    return true;
}

}  // namespace

std::optional<FreeholdUpkeepSettings> FreeholdUpkeepSettings::parse(const std::string& json_text, std::string* error) {
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(json_text);
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return std::nullopt;
    }
    if (!root.is_object()) {
        if (error) *error = "root must be a JSON object";
        return std::nullopt;
    }
    FreeholdUpkeepSettings s;
    if (!root.contains("upkeep")) return s;
    const auto& up = root.at("upkeep");
    if (!up.is_object()) {
        if (error) *error = "upkeep must be a JSON object";
        return std::nullopt;
    }
    if (up.contains("enabled")) {
        if (!up.at("enabled").is_boolean()) {
            if (error) *error = "upkeep.enabled must be a boolean";
            return std::nullopt;
        }
        s.enabled = up.at("enabled").get<bool>();
    }
    if (!read_int32(up, "period_seconds", s.period_seconds, kMinPeriodSeconds, error)) return std::nullopt;
    if (!read_int32(up, "grace_seconds", s.grace_seconds, kMinGraceSeconds, error)) return std::nullopt;
    if (!read_int32(up, "check_interval_seconds", s.check_interval_seconds, kMinCheckIntervalSeconds, error)) return std::nullopt;
    if (!read_gold(up, "gold_small", s.gold_small, error)) return std::nullopt;
    if (!read_gold(up, "gold_medium", s.gold_medium, error)) return std::nullopt;
    if (!read_gold(up, "gold_large", s.gold_large, error)) return std::nullopt;
    return s;
}

FreeholdUpkeepSettings FreeholdUpkeepSettings::load(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        spdlog::warn("[FreeholdUpkeep] {} not found; using default upkeep settings (S={}g, M={}g, L={}g, enabled={})",
                     path.string(), FreeholdUpkeepSettings{}.gold_small, FreeholdUpkeepSettings{}.gold_medium,
                     FreeholdUpkeepSettings{}.gold_large, FreeholdUpkeepSettings{}.enabled);
        return {};
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    std::string error;
    if (const auto parsed = parse(buf.str(), &error)) return *parsed;
    spdlog::warn("[FreeholdUpkeep] failed to parse {} ({}); using default upkeep settings", path.string(), error);
    return {};
}

int64_t FreeholdUpkeepSettings::base_gold(std::optional<FreeholdVariant> variant) const {
    if (!variant) return gold_small;
    switch (*variant) {
        case FreeholdVariant::Freehold01: return gold_small;
        case FreeholdVariant::Freehold02: return gold_medium;
        case FreeholdVariant::Freehold03: return gold_large;
    }
    return gold_small;
}

int64_t FreeholdUpkeepSettings::bill_copper(std::optional<FreeholdVariant> variant, double live_rate_factor) const {
    if (!enabled || !std::isfinite(live_rate_factor) || live_rate_factor <= 0.0) return 0;
    const int64_t gold = base_gold(variant);
    if (gold <= 0) return 0;
    const double scaled = static_cast<double>(gold) * static_cast<double>(kCopperPerGold) * live_rate_factor;
    if (!std::isfinite(scaled) || scaled <= 0.0) return 0;
    if (scaled >= static_cast<double>(std::numeric_limits<int64_t>::max())) return std::numeric_limits<int64_t>::max();
    return std::max<int64_t>(0, static_cast<int64_t>(std::llround(scaled)));
}

const char* FreeholdUpkeepSettings::variant_label(std::optional<FreeholdVariant> variant) {
    if (!variant) return "Unknown";
    switch (*variant) {
        case FreeholdVariant::Freehold01: return "Small";
        case FreeholdVariant::Freehold02: return "Medium";
        case FreeholdVariant::Freehold03: return "Large";
    }
    return "Unknown";
}

std::string FreeholdUpkeepSettings::format_copper(int64_t copper) {
    if (copper <= 0) return "0c";
    const int64_t gold = copper / kCopperPerGold;
    const int64_t silver = (copper % kCopperPerGold) / kCopperPerSilver;
    const int64_t rem = copper % kCopperPerSilver;
    std::string out;
    if (gold > 0) out += std::to_string(gold) + "g";
    if (silver > 0) out += (out.empty() ? "" : " ") + std::to_string(silver) + "s";
    if (rem > 0) out += (out.empty() ? "" : " ") + std::to_string(rem) + "c";
    return out;
}

std::string FreeholdUpkeepSettings::format_remaining(int64_t seconds) {
    if (seconds <= 0) return "due now";
    const int64_t days = seconds / 86400;
    const int64_t hours = (seconds % 86400) / 3600;
    const int64_t minutes = (seconds % 3600) / 60;
    if (days > 0) return fmt::format("{}d {}h", days, hours);
    if (hours > 0) return fmt::format("{}h {}m", hours, minutes);
    if (minutes > 0) return fmt::format("{}m", minutes);
    return fmt::format("{}s", seconds);
}

std::string FreeholdUpkeepSettings::utc_text(int64_t unix_seconds) {
    return fmt::format("{:%Y-%m-%d %H:%M:%S} UTC", std::chrono::sys_seconds{std::chrono::seconds{unix_seconds}});
}

}  // namespace aoc::freeholds
