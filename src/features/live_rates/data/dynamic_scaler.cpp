#include "features/live_rates/data/dynamic_scaler.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>

namespace aoc::live_rates {

namespace {

void add_warning(std::vector<std::string>* warnings, const std::string& text) {
    if (warnings) warnings->push_back(text);
}

void parse_curve_map(const nlohmann::json& obj, std::map<std::string, std::vector<CurveAnchor>>& into,
                     std::vector<std::string>* warnings) {
    for (const auto& [key, arr] : obj.items()) {
        if (is_combat_invariant_rate(key)) {
            add_warning(warnings, "curve for combat-invariant rate \"" + key + "\" is ignored");
            continue;
        }
        if (!arr.is_array() || arr.empty()) {
            add_warning(warnings, "curve \"" + key + "\" is empty or not an array; ignored");
            continue;
        }
        std::vector<CurveAnchor> points;
        points.reserve(arr.size());
        bool valid = true;
        for (const auto& pair : arr) {
            if (!pair.is_array() || pair.size() != 2 || !pair[0].is_number() || !pair[1].is_number()) {
                valid = false;
                break;
            }
            const double n = pair[0].get<double>();
            const double v = pair[1].get<double>();
            if (!std::isfinite(n) || !(n > 0.0) || !std::isfinite(v) || !(v > 0.0)) {
                valid = false;
                break;
            }
            points.push_back({n, v});
        }
        if (!valid || points.empty()) {
            add_warning(warnings, "curve \"" + key + "\" holds an invalid anchor; ignored");
            continue;
        }
        std::sort(points.begin(), points.end(), [](const CurveAnchor& a, const CurveAnchor& b) { return a.n < b.n; });
        into[key] = std::move(points);
    }
}

void parse_string_array(const nlohmann::json& obj, const char* key, std::vector<std::string>& out) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array()) return;
    out.clear();
    for (const auto& item : *it)
        if (item.is_string() && !item.get<std::string>().empty()) out.push_back(item.get<std::string>());
}

}  // namespace

double interpolate_log_curve(const std::vector<CurveAnchor>& anchors, double n) {
    if (anchors.empty()) return 1.0;
    if (!std::isfinite(n) || n <= anchors.front().n) return anchors.front().value;
    if (n >= anchors.back().n) return anchors.back().value;
    for (size_t i = 1; i < anchors.size(); ++i) {
        const auto& lo = anchors[i - 1];
        const auto& hi = anchors[i];
        if (n > hi.n) continue;
        if (!(hi.n > lo.n)) return hi.value;
        const double t = (std::log(n) - std::log(lo.n)) / (std::log(hi.n) - std::log(lo.n));
        return lo.value + std::clamp(t, 0.0, 1.0) * (hi.value - lo.value);
    }
    return anchors.back().value;
}

double step_ema(double previous, double sample, double dt_seconds, double tau_seconds) {
    if (!std::isfinite(sample) || sample < 0.0) return previous;
    if (!std::isfinite(previous) || !(tau_seconds > 0.0)) return sample;
    if (!(dt_seconds > 0.0)) return previous;
    const double alpha = 1.0 - std::exp(-dt_seconds / tau_seconds);
    return previous + alpha * (sample - previous);
}

DynamicTuningConfig DynamicTuningConfig::parse(const nlohmann::json& doc, std::vector<std::string>* warnings) {
    DynamicTuningConfig cfg;
    if (!doc.is_object()) {
        add_warning(warnings, "config/dynamic-tuning.json is not a JSON object; disabled");
        return cfg;
    }
    if (const auto it = doc.find("enabled"); it != doc.end()) {
        if (it->is_boolean()) cfg.enabled = it->get<bool>();
        else add_warning(warnings, "enabled is not true/false");
    }
    if (const auto it = doc.find("mode"); it != doc.end()) {
        if (it->is_string()) {
            const auto text = it->get<std::string>();
            if (text == "active") cfg.mode = DynamicMode::Active;
            else if (text == "shadow") cfg.mode = DynamicMode::Shadow;
            else add_warning(warnings, "mode must be \"active\" or \"shadow\"; kept shadow");
        } else {
            add_warning(warnings, "mode is not a string; kept shadow");
        }
    }
    const auto read_int = [&](const nlohmann::json& obj, const char* key, int& dst, int lo, int hi) {
        const auto it = obj.find(key);
        if (it == obj.end()) return;
        if (!it->is_number_integer()) {
            add_warning(warnings, std::string(key) + " is not an integer");
            return;
        }
        const int64_t v = it->get<int64_t>();
        if (v < lo || v > hi) {
            add_warning(warnings, std::string(key) + " is out of range");
            return;
        }
        dst = static_cast<int>(v);
    };
    const auto read_i64 = [&](const nlohmann::json& obj, const char* key, int64_t& dst, int64_t lo, int64_t hi) {
        const auto it = obj.find(key);
        if (it == obj.end()) return;
        if (!it->is_number_integer()) {
            add_warning(warnings, std::string(key) + " is not an integer");
            return;
        }
        const int64_t v = it->get<int64_t>();
        if (v < lo || v > hi) {
            add_warning(warnings, std::string(key) + " is out of range");
            return;
        }
        dst = v;
    };
    const auto read_double = [&](const nlohmann::json& obj, const char* key, double& dst, double lo, double hi) {
        const auto it = obj.find(key);
        if (it == obj.end()) return;
        if (!it->is_number()) {
            add_warning(warnings, std::string(key) + " is not a number");
            return;
        }
        const double v = it->get<double>();
        if (!std::isfinite(v) || v < lo || v > hi) {
            add_warning(warnings, std::string(key) + " is out of range");
            return;
        }
        dst = v;
    };
    read_double(doc, "max_boost", cfg.max_boost, 1.0, 10.0);
    if (const auto it = doc.find("population"); it != doc.end() && it->is_object()) {
        const auto& p = *it;
        read_int(p, "min_level", cfg.population.min_level, 1, 50);
        read_int(p, "econ_window_hours", cfg.population.econ_window_hours, 1, 720);
        read_int(p, "econ_poll_seconds", cfg.population.econ_poll_seconds, 10, 86400);
        read_double(p, "max_account_hours_per_day", cfg.population.max_account_hours_per_day, 1.0, 24.0);
        read_int(p, "live_sample_seconds", cfg.population.live_sample_seconds, 5, 3600);
        read_double(p, "live_ema_tau_seconds", cfg.population.live_ema_tau_seconds, 30.0, 86400.0);
        read_double(p, "fallback_n_econ", cfg.population.fallback_n_econ, 1.0, 100000.0);
    }
    if (const auto it = doc.find("econ_guard"); it != doc.end() && it->is_object()) {
        const auto& g = *it;
        if (const auto eit = g.find("enabled"); eit != g.end() && eit->is_boolean())
            cfg.econ_guard.enabled = eit->get<bool>();
        read_int(g, "eval_interval_hours", cfg.econ_guard.eval_interval_hours, 1, 168);
        read_int(g, "window_days", cfg.econ_guard.window_days, 1, 30);
        read_i64(g, "min_ledger_events", cfg.econ_guard.min_ledger_events, 0, 10000000);
        read_i64(g, "min_active_accounts", cfg.econ_guard.min_active_accounts, 0, 1000000);
        read_double(g, "target_faucet_sink_ratio", cfg.econ_guard.target_faucet_sink_ratio, 0.5, 2.0);
        read_double(g, "deadband", cfg.econ_guard.deadband, 0.0, 0.5);
        read_double(g, "max_daily_step", cfg.econ_guard.max_daily_step, 0.001, 0.25);
        read_double(g, "min_trim", cfg.econ_guard.min_trim, 0.5, 1.0);
        read_double(g, "max_trim", cfg.econ_guard.max_trim, 1.0, 2.0);
        read_double(g, "target_weekly_hub_node_xp_per_player", cfg.econ_guard.target_weekly_hub_node_xp_per_player,
                    100.0, 1e9);
        parse_string_array(g, "faucet_reasons", cfg.econ_guard.faucet_reasons);
        parse_string_array(g, "sink_reasons", cfg.econ_guard.sink_reasons);
    }
    if (const auto it = doc.find("slow_curves"); it != doc.end() && it->is_object())
        parse_curve_map(*it, cfg.slow_curves, warnings);
    if (const auto it = doc.find("fast_curves"); it != doc.end() && it->is_object())
        parse_curve_map(*it, cfg.fast_curves, warnings);
    return cfg;
}

DynamicTuningConfig DynamicTuningConfig::load(const std::filesystem::path& path, std::vector<std::string>* warnings,
                                              bool* missing) {
    std::ifstream input(path);
    if (missing) *missing = !input;
    if (!input) return {};
    return parse(nlohmann::json::parse(input), warnings);
}

void DynamicScaler::configure(DynamicTuningConfig config) {
    config_ = std::move(config);
    if (!has_n_econ_) n_econ_ = config_.population.fallback_n_econ;
    copper_trim_ = std::clamp(copper_trim_, config_.econ_guard.min_trim, config_.econ_guard.max_trim);
    node_xp_trim_ = std::clamp(node_xp_trim_, config_.econ_guard.min_trim, config_.econ_guard.max_trim);
}

void DynamicScaler::set_n_econ(double n_econ) {
    if (!std::isfinite(n_econ) || n_econ < 0.0) return;
    n_econ_ = std::max(1.0, n_econ);
    has_n_econ_ = true;
}

void DynamicScaler::sample_live_online(double players_online, double dt_seconds) {
    if (!std::isfinite(players_online) || players_online < 0.0) return;
    if (!has_n_live_) {
        n_live_ = players_online;
        has_n_live_ = true;
        return;
    }
    n_live_ = step_ema(n_live_, players_online, dt_seconds, config_.population.live_ema_tau_seconds);
}

double DynamicScaler::nudge_trim(double current, double error_ratio, const EconGuardConfig& guard) {
    if (!std::isfinite(error_ratio) || std::abs(error_ratio) <= guard.deadband) return current;
    const double signed_excess = error_ratio > 0.0 ? (error_ratio - guard.deadband) : (error_ratio + guard.deadband);
    const double step = std::clamp(signed_excess * 0.5, -guard.max_daily_step, guard.max_daily_step);
    return std::clamp(current * (1.0 + step), guard.min_trim, guard.max_trim);
}

void DynamicScaler::evaluate_economy(const EconomySample& sample) {
    const auto& g = config_.econ_guard;
    if (!g.enabled) {
        copper_trim_ = 1.0;
        node_xp_trim_ = 1.0;
        net_copper_ratio_ = g.target_faucet_sink_ratio;
        return;
    }
    if (sample.ledger_events < g.min_ledger_events || sample.active_accounts < g.min_active_accounts) return;

    // Faucets > target * sinks => economy running hot => lower copper_trim (< 1.0) to cool loot_glint & tighten saturation.
    const double sinks = std::max(sample.copper_sinks, 1.0);
    net_copper_ratio_ = sample.copper_faucets / sinks;
    const double copper_error = (g.target_faucet_sink_ratio - net_copper_ratio_) / std::max(g.target_faucet_sink_ratio, 0.1);
    copper_trim_ = nudge_trim(copper_trim_, copper_error, g);

    if (sample.has_node_xp && sample.weekly_hub_node_xp > 0.0 && g.target_weekly_hub_node_xp_per_player > 0.0) {
        const double target_xp = g.target_weekly_hub_node_xp_per_player * std::max(n_econ_, 1.0);
        const double xp_error = (target_xp - sample.weekly_hub_node_xp) / target_xp;
        node_xp_trim_ = nudge_trim(node_xp_trim_, xp_error, g);
    }
}

DynamicSnapshot DynamicScaler::evaluate(std::string updated_at_utc) const {
    DynamicSnapshot snap;
    snap.enabled = config_.enabled;
    snap.mode = config_.mode;
    snap.n_econ = n_econ_;
    snap.n_live = n_live_;
    snap.copper_trim = copper_trim_;
    snap.node_xp_trim = node_xp_trim_;
    snap.net_copper_ratio = net_copper_ratio_;
    snap.updated_at_utc = std::move(updated_at_utc);

    const bool apply_live = config_.enabled && config_.mode == DynamicMode::Active;
    const auto capped = [this](double v) { return std::clamp(v, 1.0 / config_.max_boost, config_.max_boost); };

    for (const auto& [key, anchors] : config_.slow_curves) {
        if (is_combat_invariant_rate(key)) continue;
        double v = interpolate_log_curve(anchors, n_econ_);
        if (config_.econ_guard.enabled) {
            if (key == "loot_glint") v *= copper_trim_;
            else if (key == "turn_in_saturation" && copper_trim_ > 0.0) v /= copper_trim_;
            else if (key == "xp_node") v *= node_xp_trim_;
        }
        v = capped(v);
        snap.computed_rates[key] = v;
        snap.applied_rates[key] = apply_live ? v : 1.0;
    }
    for (const auto& [key, anchors] : config_.fast_curves) {
        if (is_combat_invariant_rate(key)) continue;
        // Congestion relief is strictly monotonic and never exceeds 1.0 (never slows down low pop).
        const double raw = capped(std::min(1.0, interpolate_log_curve(anchors, std::max(1.0, n_live_))));
        // Quantize gather_spacing to 0.02 steps so 60s EMA drift cannot trigger repeated world-wide top-ups.
        const double v = (key == "gather_spacing") ? std::round(raw * 50.0) / 50.0 : raw;
        snap.computed_rates[key] = v;
        snap.applied_rates[key] = apply_live ? v : 1.0;
    }

    if (const auto it = snap.applied_rates.find("caravan_hp"); it != snap.applied_rates.end())
        snap.caravan_hp = it->second;
    if (const auto it = snap.applied_rates.find("turn_in_saturation"); it != snap.applied_rates.end())
        snap.turn_in_saturation = it->second;
    if (const auto it = snap.applied_rates.find("settlement_crate_credit"); it != snap.applied_rates.end())
        snap.settlement_crate_credit = it->second;
    if (const auto it = snap.applied_rates.find("settlement_generation"); it != snap.applied_rates.end())
        snap.settlement_generation = it->second;
    if (const auto it = snap.applied_rates.find("settlement_treasury"); it != snap.applied_rates.end())
        snap.settlement_treasury = it->second;
    if (const auto it = snap.applied_rates.find("settlement_build_time"); it != snap.applied_rates.end())
        snap.settlement_build_time = it->second;
    return snap;
}

}  // namespace aoc::live_rates
