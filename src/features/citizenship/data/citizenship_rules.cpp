#include "features/citizenship/data/citizenship_rules.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <type_traits>
#include <utility>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

namespace aoc::world {

namespace {
// An optional string-valued setting: absent keeps the default, an unknown value throws rather than falls back.
template <class T>
void choose(const nlohmann::json& section, const char* key, T& field,
            std::initializer_list<std::pair<const char*, T>> options) {
    if (!section.contains(key)) return;
    const auto text = section.at(key).get<std::string>();
    for (const auto& [name, value] : options)
        if (text == name) { field = value; return; }
    throw std::runtime_error(std::string("dues.") + key + ": unknown value \"" + text + "\"");
}

uint64_t hex(const nlohmann::json& j, const char* key) { return std::stoull(j.at(key).get<std::string>(), nullptr, 16); }
}  // namespace

CitizenshipRules::Dues CitizenshipRules::dues(int32_t highest_level, int32_t rank) const {
    Dues out;
    out.level_impact = std::max(minimum_impact, static_cast<double>(highest_level) / level_divisor);
    out.rank_impact = std::max(minimum_impact, static_cast<double>(rank) / rank_divisor);
    out.non_property_owner_impact = non_property_owner_impact;
    out.required = required_from(out.level_impact, out.rank_impact, out.non_property_owner_impact);
    return out;
}

int32_t CitizenshipRules::required_from(double level_impact, double rank_impact, double non_property_owner) const {
    const double product = base_vouchers * level_impact * rank_impact * non_property_owner;
    switch (rounding) {
        case Rounding::Round: return static_cast<int32_t>(std::round(product));
        case Rounding::Ceil: return static_cast<int32_t>(std::ceil(product));
        case Rounding::Floor: break;
    }
    return static_cast<int32_t>(std::floor(product));
}

int64_t CitizenshipRules::next_due(int64_t after) const {
    const int64_t period = static_cast<int64_t>(period_weeks) * 7 * 86400;
    const int64_t behind = after - anchor_unix;
    // Ticks on the grid are anchor + k * period; the first strictly after `after` (floor division, k may be < 0).
    const int64_t k = (behind >= 0 ? behind / period : -((-behind + period - 1) / period)) + 1;
    return anchor_unix + k * period;
}

CitizenshipRules CitizenshipRules::load(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("cannot open " + path.string());
    try {
        nlohmann::json document;
        stream >> document;
        CitizenshipRules rules;
        rules.fee_vouchers = document.at("fee_vouchers").get<int32_t>();
        rules.tax_voucher_item = hex(document, "tax_voucher_item");
        rules.tax_receipts_tier = hex(document, "tax_receipts_currency_tier");
        rules.add_response_id = hex(document, "add_response_id");
        rules.remove_response_id = hex(document, "remove_response_id");
        rules.vendor_def = hex(document, "vendor_def");
        rules.min_level = document.at("min_level").get<int32_t>();
        rules.renounce_cooldown_seconds = document.at("renounce_cooldown_seconds").get<int64_t>();
        const auto& dues = document.at("dues");
        rules.base_vouchers = dues.at("base_vouchers").get<int32_t>();
        rules.level_divisor = dues.at("level_divisor").get<int32_t>();
        rules.rank_divisor = dues.at("rank_divisor").get<int32_t>();
        rules.non_property_owner_impact = dues.at("non_property_owner_impact").get<double>();
        rules.period_weeks = dues.at("period_weeks").get<int32_t>();
        rules.anchor_unix = dues.at("anchor_unix").get<int64_t>();
        rules.overdue_days = dues.at("overdue_days").get<int32_t>();
        rules.late_fee = dues.at("late_fee").get<int32_t>();
        choose(dues, "snapshot", rules.snapshot, {{"period_roll", Snapshot::PeriodRoll}, {"live", Snapshot::Live}});
        choose(dues, "rank", rules.rank_mode, {{"position", RankMode::Position}, {"join_order", RankMode::JoinOrder}});
        choose(dues, "level", rules.level_mode, {{"account_highest", LevelMode::AccountHighest}, {"character", LevelMode::Character}});
        choose(dues, "rounding", rules.rounding, {{"floor", Rounding::Floor}, {"round", Rounding::Round}, {"ceil", Rounding::Ceil}});
        if (dues.contains("minimum_impact")) rules.minimum_impact = dues.at("minimum_impact").get<double>();
        if (rules.level_divisor <= 0 || rules.rank_divisor <= 0 || rules.period_weeks <= 0 || rules.fee_vouchers < 0)
            throw std::runtime_error("a divisor, the period or the fee is out of range");
        return rules;
    } catch (const std::exception& ex) {
        throw std::runtime_error(path.string() + ": " + ex.what());
    }
}

}  // namespace aoc::world
