#include "features/lawless/data/lawless_tuning.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace aoc::lawless {

namespace {

[[noreturn]] void malformed(const std::string& what) { throw std::runtime_error("lawless.json: " + what); }

uint64_t parse_zoi_id(const nlohmann::json& value) {
    if (value.is_string()) {
        const std::string& text = value.get_ref<const std::string&>();
        std::string_view digits = text;
        if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits.remove_prefix(2);
        uint64_t found = 0;
        const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), found, 16);
        if (error != std::errc{} || end != digits.data() + digits.size() || found == 0) {
            malformed("open_ocean_zoi_id \"" + text + "\" is not a nonzero hex record id");
        }
        return found;
    }
    if (value.is_number_unsigned()) {
        const uint64_t found = value.get<uint64_t>();
        if (found == 0) malformed("open_ocean_zoi_id must be nonzero");
        return found;
    }
    if (value.is_number_integer()) {
        const int64_t raw = value.get<int64_t>();
        if (raw <= 0) malformed("open_ocean_zoi_id must be positive");
        return static_cast<uint64_t>(raw);
    }
    malformed("open_ocean_zoi_id must be a hex string or positive integer");
}

double parse_non_negative(const nlohmann::json& value, const char* key) {
    if (!value.is_number()) malformed(std::string(key) + " must be a number");
    const double number = value.get<double>();
    if (!std::isfinite(number) || number < 0.0) malformed(std::string(key) + " must be finite and >= 0");
    return number;
}

}  // namespace

LawlessTuning LawlessTuning::from_json(const nlohmann::json& document) {
    if (!document.is_object()) malformed("root is not a JSON object");
    LawlessTuning tuning;
    if (const auto it = document.find("extend_open_ocean"); it != document.end()) {
        if (!it->is_boolean()) malformed("extend_open_ocean must be a boolean");
        tuning.extend_open_ocean = it->get<bool>();
    }
    if (const auto it = document.find("open_ocean_zoi_id"); it != document.end()) {
        tuning.open_ocean_zoi_id = parse_zoi_id(*it);
    }
    if (const auto it = document.find("max_height_above_sea_cm"); it != document.end()) {
        tuning.max_height_above_sea_cm = parse_non_negative(*it, "max_height_above_sea_cm");
    }
    if (const auto it = document.find("max_depth_below_sea_cm"); it != document.end()) {
        tuning.max_depth_below_sea_cm = parse_non_negative(*it, "max_depth_below_sea_cm");
    }
    return tuning;
}

LawlessTuning LawlessTuning::load(const std::filesystem::path& path) {
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return LawlessTuning{};
    try {
        std::ifstream stream(path);
        if (!stream) {
            spdlog::warn("[Lawless] tuning: cannot open {} -- retail behaviour", path.string());
            return LawlessTuning{};
        }
        const auto document = nlohmann::json::parse(stream);
        return from_json(document);
    } catch (const std::exception& ex) {
        spdlog::warn("[Lawless] tuning: cannot read {}: {} -- retail behaviour", path.string(), ex.what());
        return LawlessTuning{};
    }
}

uint64_t LawlessTuning::resolve_zoi(uint64_t painted_zoi_id, bool is_open_ocean) const {
    if (painted_zoi_id != 0) return painted_zoi_id;
    return (extend_open_ocean && is_open_ocean) ? open_ocean_zoi_id : 0;
}

}  // namespace aoc::lawless
