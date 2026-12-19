#pragma once
// Automatic dynamic population and actual-economy tuner (config/dynamic-tuning.json, docs/dev-settings.md).
// Pure math, curve interpolation, EMA, deadband/slew closed-loop trim, and config parser with zero database
// or GameServer coupling so every rule is fast and unit-testable in isolation (test_dynamic_scaler).
//
// Two timescales:
//   - N_econ (slow): 7-day rolling active player-hours / 168 (capped per unique account), scaling progression,
//     yield, caravan_hp, and UI-honest turn_in_saturation smoothly from N = 1 to N = 3,000.
//   - N_live (fast): 20-minute EMA of live players_online, scaling congestion relief (harvest_respawn,
//     gather_spacing) monotonically without penalizing low population.
//   - Econ guard (daily): bounded +/-15% closed-loop trim from real money_ledger faucets/sinks and node XP.
//
// Combat core (damage_*, xp_character, move_*, death_wear) is strictly invariant and never scaled here.
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "features/live_rates/data/live_rates.h"

namespace aoc::live_rates {

struct CurveAnchor {
    double n = 1.0;
    double value = 1.0;
};

struct PopulationConfig {
    int min_level = 5;
    int econ_window_hours = 168;
    int econ_poll_seconds = 900;
    double max_account_hours_per_day = 16.0;
    int live_sample_seconds = 60;
    double live_ema_tau_seconds = 1200.0;
    double fallback_n_econ = 150.0;
};

struct EconGuardConfig {
    bool enabled = true;
    int eval_interval_hours = 24;
    int window_days = 7;
    int64_t min_ledger_events = 500;
    int64_t min_active_accounts = 15;
    double target_faucet_sink_ratio = 1.05;
    double deadband = 0.03;
    double max_daily_step = 0.05;
    double min_trim = 0.85;
    double max_trim = 1.15;
    double target_weekly_hub_node_xp_per_player = 18000.0;
    std::vector<std::string> faucet_reasons;
    std::vector<std::string> sink_reasons;
};

struct DynamicTuningConfig {
    bool enabled = false;
    DynamicMode mode = DynamicMode::Shadow;
    // Hard limit on every applied factor, both ways: [1 / max_boost, max_boost] (owner decision 2026-11-25).
    double max_boost = 1.5;
    PopulationConfig population;
    EconGuardConfig econ_guard;
    std::map<std::string, std::vector<CurveAnchor>> slow_curves;
    std::map<std::string, std::vector<CurveAnchor>> fast_curves;

    static DynamicTuningConfig parse(const nlohmann::json& document, std::vector<std::string>* warnings = nullptr);
    static DynamicTuningConfig load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                                    bool* missing = nullptr);
};

/// Real-world economy sample queried from Postgres once per econ_guard.eval_interval_hours.
struct EconomySample {
    int64_t ledger_events = 0;
    int64_t active_accounts = 0;
    double copper_faucets = 0.0;
    double copper_sinks = 0.0;
    double weekly_hub_node_xp = 0.0;
    bool has_node_xp = false;
};

/// Piecewise linear interpolation in log(N) over sorted positive anchors, clamped at both ends.
double interpolate_log_curve(const std::vector<CurveAnchor>& anchors, double n);

/// Advances an exponential moving average with time constant `tau_seconds` over step `dt_seconds`.
double step_ema(double previous, double sample, double dt_seconds, double tau_seconds);

class DynamicScaler {
public:
    DynamicScaler() = default;

    void configure(DynamicTuningConfig config);
    const DynamicTuningConfig& config() const { return config_; }

    /// Feeds a fresh slow-population reading (active player-hours / window_hours).
    void set_n_econ(double n_econ);

    /// Feeds a live players_online sample and advances the N_live EMA over `dt_seconds`.
    void sample_live_online(double players_online, double dt_seconds);

    /// Evaluates one daily closed-loop economy guard tick, updating bounded copper & node XP trims.
    void evaluate_economy(const EconomySample& sample);

    /// Computes current dynamic multipliers (respecting enabled/mode and combat invariance).
    DynamicSnapshot evaluate(std::string updated_at_utc = {}) const;

    double n_econ() const { return n_econ_; }
    double n_live() const { return n_live_; }
    double copper_trim() const { return copper_trim_; }
    double node_xp_trim() const { return node_xp_trim_; }
    double net_copper_ratio() const { return net_copper_ratio_; }

private:
    static double nudge_trim(double current, double error_ratio, const EconGuardConfig& guard);

    DynamicTuningConfig config_;
    bool has_n_econ_ = false;
    bool has_n_live_ = false;
    double n_econ_ = 150.0;
    double n_live_ = 0.0;
    double copper_trim_ = 1.0;
    double node_xp_trim_ = 1.0;
    double net_copper_ratio_ = 1.0;
};

}  // namespace aoc::live_rates
