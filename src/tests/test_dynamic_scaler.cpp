// Unit tests for the automatic dynamic population & economy scaler (src/features/live_rates/data/dynamic_scaler.h),
// live_rates tuner-alone composition (src/features/live_rates/data/live_rates.h), and config/balance.json +
// config/dynamic-tuning.json parsing. No database needed; registered through AOC_TEST_TARGETS.
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/dynamic_scaler.h"
#include "features/live_rates/data/live_rates.h"
#include "features/nodes/data/node_experience.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifndef AOC_TEST_OVERLAY_DIRS
#define AOC_TEST_OVERLAY_DIRS ""
#endif

namespace {

using namespace aoc::live_rates;

struct ResolvedConfig {
    std::filesystem::path path;
    bool from_overlay = false;
};

ResolvedConfig resolve_test_config(const char* filename) {
    std::vector<std::filesystem::path> overlays;
    const std::string raw = AOC_TEST_OVERLAY_DIRS;
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t sep = raw.find('|', pos);
        const std::string part = raw.substr(pos, sep == std::string::npos ? sep : sep - pos);
        if (!part.empty()) overlays.emplace_back(part);
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it) {
        const auto candidate = *it / filename;
        if (std::filesystem::is_regular_file(candidate)) return {candidate, true};
    }
    return {std::filesystem::path(AOC_REPO_ROOT) / "config" / filename, false};
}

void check(bool condition, const std::string& message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        std::exit(1);
    }
}

bool near(double a, double b, double eps = 1e-6) {
    return std::fabs(a - b) <= eps;
}

void test_log_interpolation() {
    const std::vector<CurveAnchor> curve = {
        {1.0, 30.0},
        {10.0, 12.0},
        {100.0, 4.0},
        {1000.0, 1.0},
    };
    check(near(interpolate_log_curve(curve, 0.0), 30.0), "N=0 clamps to first anchor");
    check(near(interpolate_log_curve(curve, 1.0), 30.0), "N=1 hits first anchor");
    check(near(interpolate_log_curve(curve, 10.0), 12.0), "N=10 hits second anchor");
    check(near(interpolate_log_curve(curve, 100.0), 4.0), "N=100 hits third anchor");
    check(near(interpolate_log_curve(curve, 1000.0), 1.0), "N=1000 hits last anchor");
    check(near(interpolate_log_curve(curve, 99999.0), 1.0), "N>max clamps to last anchor");

    // Geometric midpoint sqrt(10 * 100) = sqrt(1000) sits at t = 0.5 in log space -> linear midpoint of values (8.0).
    const double mid = interpolate_log_curve(curve, std::sqrt(1000.0));
    check(near(mid, 8.0, 1e-4), "log-space midpoint interpolates cleanly");

    // Strictly non-increasing across [1, 1000].
    double prev = interpolate_log_curve(curve, 1.0);
    for (double n : {2.0, 5.0, 10.0, 25.0, 50.0, 100.0, 250.0, 500.0, 1000.0}) {
        const double cur = interpolate_log_curve(curve, n);
        check(cur <= prev + 1e-9, "monotone non-increasing curve");
        prev = cur;
    }
    std::puts("  [ok] log-space interpolation, clamping, and monotonicity");
}

void test_ema_and_fast_monotonicity() {
    // One time constant dt = tau advances by 1 - 1/e (~63.21%).
    const double after_one_tau = step_ema(100.0, 200.0, 1200.0, 1200.0);
    const double expected = 100.0 + (1.0 - std::exp(-1.0)) * 100.0;
    check(near(after_one_tau, expected, 1e-6), "EMA step at dt=tau matches 1 - 1/e");
    check(near(step_ema(100.0, 200.0, 0.0, 1200.0), 100.0), "EMA step at dt=0 holds");

    // Load config/dynamic-tuning.json (via configured test overlays when present) and verify fast curves stay <= 1.0.
    const auto resolved = resolve_test_config("dynamic-tuning.json");
    std::vector<std::string> warnings;
    bool missing = false;
    const auto cfg = DynamicTuningConfig::load(resolved.path, &warnings, &missing);
    check(!missing, "config/dynamic-tuning.json exists");
    check(warnings.empty(), "config/dynamic-tuning.json parses with zero warnings");
    if (!resolved.from_overlay) {
        check(!cfg.enabled, "standalone core config/dynamic-tuning.json ships disabled");
        std::puts("  [ok] EMA and standalone config/dynamic-tuning.json stub");
        return;
    }
    check(cfg.enabled && cfg.mode == DynamicMode::Active, "config/dynamic-tuning.json ships active");

    for (const auto& key : {"harvest_respawn", "gather_spacing"}) {
        const auto it = cfg.fast_curves.find(key);
        check(it != cfg.fast_curves.end(), std::string("fast curve present: ") + key);
        double prev = 1.0;
        for (double n : {1.0, 5.0, 10.0, 30.0, 75.0, 150.0, 300.0, 600.0, 1200.0, 2000.0, 3000.0, 5000.0}) {
            const double v = interpolate_log_curve(it->second, n);
            check(v <= 1.0 + 1e-9, "fast curve never punishes low pop (> 1.0)");
            check(v <= prev + 1e-9, "fast curve is monotonically non-increasing with N_live");
            prev = v;
        }
    }

    // Spot-check N=150 anchor values in shipped config/dynamic-tuning.json.
    DynamicScaler scaler;
    scaler.configure(cfg);
    scaler.set_n_econ(150.0);
    scaler.sample_live_online(150.0, 0.0);
    const auto out = scaler.evaluate();
    check(near(out.applied_rates.at("xp_node"), 1.5, 1e-4), "N=150 xp_node == 1.5");
    check(near(out.applied_rates.at("xp_guild"), 1.3, 1e-4), "N=150 xp_guild == 1.3");
    check(near(out.applied_rates.at("xp_profession"), 1.08, 1e-4), "N=150 xp_profession == 1.08");
    check(near(out.applied_rates.at("harvest_yield"), 1.05, 1e-4), "N=150 harvest_yield == 1.05");
    check(near(out.applied_rates.at("loot_chance"), 1.04, 1e-4), "N=150 loot_chance == 1.04");
    check(near(out.applied_rates.at("loot_glint"), 1.0, 1e-4), "N=150 loot_glint == 1.0");
    check(near(out.caravan_hp, 0.92, 1e-4), "N=150 caravan_hp == 0.92");
    check(near(out.turn_in_saturation, 1.15, 1e-4), "N=150 turn_in_saturation == 1.15");
    check(near(out.applied_rates.at("harvest_respawn"), 0.88, 1e-4), "N=150 harvest_respawn == 0.88");
    check(near(out.applied_rates.at("gather_spacing"), 0.92, 1e-4), "N=150 gather_spacing == 0.92");

    // The shipped curves' extremes (6.0 / 0.22 / 10.0 at N=1, 0.75 / 1.85 / 0.18 / 0.35 at N=3000) all end at the
    // shipped max_boost 1.5 cap: [1/1.5, 1.5].
    check(near(cfg.max_boost, 1.5), "shipped max_boost == 1.5");
    check(!cfg.slow_curves.count("settlement_treasury") && !cfg.slow_curves.count("settlement_generation"),
          "the shipped config leaves settlement treasury and generation alone");
    scaler.set_n_econ(1.0);
    scaler.sample_live_online(1.0, 100000.0);
    const auto low = scaler.evaluate();
    check(near(low.applied_rates.at("xp_node"), 1.5, 1e-4), "N=1 xp_node capped at 1.5");
    check(near(low.caravan_hp, 1.0 / 1.5, 1e-4), "N=1 caravan_hp capped at 1/1.5");
    check(near(low.turn_in_saturation, 1.5, 1e-4), "N=1 turn_in_saturation capped at 1.5");
    check(near(low.settlement_treasury, 1.0) && near(low.settlement_generation, 1.0), "N=1 settlement treasury/generation 1.0");

    scaler.set_n_econ(3000.0);
    scaler.sample_live_online(3000.0, 100000.0);
    const auto high = scaler.evaluate();
    check(near(high.applied_rates.at("xp_node"), 0.75, 1e-4), "N=3000 xp_node == 0.75");
    check(near(high.caravan_hp, 1.5, 1e-4), "N=3000 caravan_hp capped at 1.5");
    check(near(high.turn_in_saturation, 1.0 / 1.5, 1e-4), "N=3000 turn_in_saturation capped at 1/1.5");
    check(near(high.applied_rates.at("harvest_respawn"), 1.0 / 1.5, 1e-4), "N=3000 harvest_respawn capped at 1/1.5");

    // gather_spacing is quantized to 0.02 steps so tiny EMA drift cannot continuously re-trigger rare spawn updates.
    for (double n : {65.0, 90.0, 120.0, 185.0, 240.0, 420.0, 900.0}) {
        scaler.sample_live_online(n, 100000.0);
        const double gs = scaler.evaluate().applied_rates.at("gather_spacing");
        check(near(gs * 50.0, std::round(gs * 50.0), 1e-6), "gather_spacing quantized to 0.02 increments");
    }

    // Econ guard ships with the real 640k/player weekly hub node XP target and avoids double-counted node tax reasons.
    check(near(cfg.econ_guard.target_weekly_hub_node_xp_per_player, 640000.0, 1e-3),
          "econ_guard target_weekly_hub_node_xp_per_player == 640000");
    bool has_market_tax = false, has_vendor_tax = false, has_station_tax = false;
    for (const auto& r : cfg.econ_guard.sink_reasons) {
        if (r == "marketplace_tax") has_market_tax = true;
        if (r == "vendor_tax") has_vendor_tax = true;
        if (r == "station_tax") has_station_tax = true;
    }
    check(has_market_tax && !has_vendor_tax && !has_station_tax,
          "econ_guard sinks include marketplace_tax and exclude already-counted vendor_tax/station_tax");

    std::puts("  [ok] EMA, fast-curve monotonicity, and shipped dynamic-tuning.json anchors");
}

void test_closed_loop_guard() {
    const auto resolved = resolve_test_config("dynamic-tuning.json");
    auto cfg = DynamicTuningConfig::load(resolved.path);
    if (!resolved.from_overlay) {
        cfg.enabled = true;
        cfg.mode = DynamicMode::Active;
        cfg.slow_curves["loot_glint"] = {{150.0, 1.0}};
        cfg.slow_curves["turn_in_saturation"] = {{150.0, 1.15}};
        cfg.econ_guard.enabled = true;
    }
    DynamicScaler scaler;
    scaler.configure(cfg);
    scaler.set_n_econ(150.0);
    scaler.sample_live_online(150.0, 0.0);

    // Cold-start skip: below min_ledger_events holds copper_trim == 1.0.
    EconomySample cold;
    cold.copper_faucets = 5000000.0;
    cold.copper_sinks = 1000000.0;
    cold.ledger_events = 50;  // < 500
    cold.active_accounts = 100;
    scaler.evaluate_economy(cold);
    check(near(scaler.copper_trim(), 1.0), "cold-start skips copper trim below min_ledger_events");

    // Deadband (+/-3% around target 1.05): ratio 1.07 is within ~1.9% -> no change.
    EconomySample deadband;
    deadband.copper_faucets = 1070000.0;
    deadband.copper_sinks = 1000000.0;
    deadband.ledger_events = 1000;
    deadband.active_accounts = 50;
    scaler.evaluate_economy(deadband);
    check(near(scaler.copper_trim(), 1.0), "within +/-3% deadband holds trim at 1.0");

    // Hot faucets (2.0x vs target 1.05): nudges downward by at most max_daily_step (5%) per day.
    EconomySample hot;
    hot.copper_faucets = 2000000.0;
    hot.copper_sinks = 1000000.0;
    hot.ledger_events = 1000;
    hot.active_accounts = 80;
    scaler.evaluate_economy(hot);
    check(near(scaler.copper_trim(), 0.95, 1e-4), "first hot day caps slew at -5% -> 0.95");

    // Repeated hot days clamp at min_trim (0.85), never lower.
    for (int day = 0; day < 10; ++day) scaler.evaluate_economy(hot);
    check(near(scaler.copper_trim(), 0.85, 1e-4), "sustained hot faucets hard-clamp copper_trim at 0.85");

    // Verify copper_trim lowers loot_glint and tightens turn_in_saturation (dividing by 0.85).
    const auto trimmed = scaler.evaluate();
    check(near(trimmed.applied_rates.at("loot_glint"), 1.0 * 0.85, 1e-4), "hot faucets cool loot_glint by copper_trim");
    check(near(trimmed.turn_in_saturation, 1.15 / 0.85, 1e-4), "hot faucets tighten turn_in_saturation inversely");

    // Cold faucets (0.5x vs target 1.05) walk upward by +5%/day and clamp at 1.15.
    EconomySample cold_econ;
    cold_econ.copper_faucets = 500000.0;
    cold_econ.copper_sinks = 1000000.0;
    cold_econ.ledger_events = 1000;
    cold_econ.active_accounts = 80;
    scaler.evaluate_economy(cold_econ);
    check(near(scaler.copper_trim(), 0.85 * 1.05, 1e-4), "step upward capped at +5% (0.85 * 1.05 == 0.8925)");
    for (int day = 0; day < 10; ++day) scaler.evaluate_economy(cold_econ);
    check(near(scaler.copper_trim(), 1.15, 1e-4), "sustained cold faucets hard-clamp copper_trim at 1.15");

    std::puts("  [ok] closed-loop guard: cold-start, deadband, +/-5% daily slew cap, [0.85, 1.15] bounds");
}

void test_combat_invariance_and_composition() {
    // Combat-core keys must be rejected even if injected into dynamic curves or set_dynamic().
    for (const char* forbidden : {"damage_player", "damage_creature", "xp_character", "xp_weapon",
                                  "move_player", "move_mount", "move_creature", "death_wear"}) {
        check(is_combat_invariant_rate(forbidden), std::string("combat invariant: ") + forbidden);
    }
    check(!is_combat_invariant_rate("xp_node"), "xp_node is dynamically scalable");
    check(!is_combat_invariant_rate("harvest_respawn"), "harvest_respawn is dynamically scalable");

    // Even if a broken JSON injects damage_player into slow_curves, DynamicTuningConfig::parse strips it.
    const auto bad_doc = nlohmann::json::parse(R"({
        "enabled": true,
        "mode": "active",
        "slow_curves": {
            "damage_player": [[1, 5.0], [150, 5.0]],
            "xp_node": [[1, 10.0], [150, 2.0]]
        }
    })");
    std::vector<std::string> warnings;
    const auto bad_cfg = DynamicTuningConfig::parse(bad_doc, &warnings);
    check(!warnings.empty(), "combat-core key in dynamic config emits warning");
    check(bad_cfg.slow_curves.count("damage_player") == 0, "combat-core key stripped from slow_curves");

    // Shadow mode computes diagnostics in computed_rates while keeping applied_rates and caravan_hp/turn_in at 1.0.
    DynamicTuningConfig shadow_cfg = bad_cfg;
    shadow_cfg.mode = DynamicMode::Shadow;
    DynamicScaler s;
    s.configure(shadow_cfg);
    s.set_n_econ(150.0);
    const auto shadow_snap = s.evaluate();
    check(near(shadow_snap.computed_rates.at("xp_node"), 1.5, 1e-4), "shadow mode computes target rates, capped at max_boost");
    check(near(shadow_snap.applied_rates.at("xp_node"), 1.0), "shadow mode holds applied rates at 1.0");
    // A shadow snapshot hands no rows on, so the operator's panel value stands (live 2026-11-25: glint 0.5 read 1.0).
    check(dynamic_rows_of(shadow_snap).empty(), "a shadow snapshot hands no dynamic rows on");
    load({{"xp_node", 0.5}});
    clear_dynamic();
    set_dynamic(dynamic_rows_of(shadow_snap));
    check(near(factor(Rate::XpNode), 0.5) && !tuner_owns(Rate::XpNode), "in shadow the operator's xp_node 0.5 stands");
    DynamicTuningConfig active_cfg = shadow_cfg;
    active_cfg.mode = DynamicMode::Active;
    DynamicScaler a;
    a.configure(active_cfg);
    a.set_n_econ(150.0);
    set_dynamic(dynamic_rows_of(a.evaluate()));
    check(near(factor(Rate::XpNode), 1.5) && tuner_owns(Rate::XpNode), "an active snapshot's rows own xp_node");
    load({});
    clear_dynamic();
    check(near(shadow_snap.caravan_hp, 1.0) && near(shadow_snap.turn_in_saturation, 1.0),
          "shadow mode holds caravan_hp and turn_in_saturation at 1.0");

    // max_boost caps every factor both ways: 2.0 -> 1.5, 0.3 -> 1/1.5; a wider max_boost lets 2.0 through.
    {
        auto cap_cfg = DynamicTuningConfig::parse(nlohmann::json::parse(R"({
            "enabled": true, "mode": "active",
            "slow_curves": {"xp_node": [[1, 2.0], [3000, 2.0]], "settlement_build_time": [[1, 0.3], [3000, 0.3]]},
            "fast_curves": {"harvest_respawn": [[1, 0.2], [3000, 0.2]]}
        })"));
        check(near(cap_cfg.max_boost, 1.5), "max_boost defaults to 1.5");
        DynamicScaler capped;
        capped.configure(cap_cfg);
        capped.set_n_econ(70.0);
        capped.sample_live_online(70.0, 0.0);
        const auto snap = capped.evaluate();
        check(near(snap.applied_rates.at("xp_node"), 1.5), "a boost is capped at max_boost");
        check(near(snap.applied_rates.at("settlement_build_time"), 1.0 / 1.5), "a shrink is capped at 1 / max_boost");
        check(near(snap.applied_rates.at("harvest_respawn"), 1.0 / 1.5), "fast curves are capped too");
        cap_cfg.max_boost = 3.0;
        capped.configure(cap_cfg);
        check(near(capped.evaluate().applied_rates.at("xp_node"), 2.0), "max_boost from the config widens the cap");
    }

    // A key the active tuner steers takes the tuner's value alone; every other key the operator's (no product).
    load({});
    clear_dynamic();
    set_dynamic({{"xp_node", 2.4}, {"damage_player", 3.0}, {"harvest_respawn", 0.5}});
    check(near(factor(Rate::DamagePlayer), 1.0), "set_dynamic refuses combat-invariant damage_player");
    check(!tuner_owns(Rate::DamagePlayer), "the tuner never owns a combat-invariant key");
    check(near(factor(Rate::XpNode), 2.4), "applied xp_node == dynamic 2.4");
    check(tuner_owns(Rate::XpNode), "the tuner owns xp_node");
    check(near(operator_factor_of("xp_node").value_or(0.0), 1.0), "operator xp_node stays 1.0");
    check(near(dynamic_factor_of("xp_node").value_or(0.0), 2.4), "dynamic xp_node == 2.4");

    // Operator sets xp_node = 0.5 and xp_guild = 0.5: xp_node stays the tuner's 2.4, xp_guild (no tuner row) is 0.5.
    load({{"xp_node", 0.5}, {"xp_guild", 0.5}});
    check(near(factor(Rate::XpNode), 2.4), "operator 0.5 does not multiply the tuner's 2.4");
    check(near(factor(Rate::XpGuild), 0.5), "a key without a tuner row keeps the operator's 0.5");
    check(!tuner_owns(Rate::XpGuild), "the tuner does not own xp_guild");

    // AOC_NODE_XP_RATE is not applied while the tuner owns xp_node: 100 at env rate 2 earns 100 x 2.4, not 100 x 2 x 2.4.
    check(aoc::world::NodeExperience::scaled(100, 2) == 240, "the env node rate is skipped under the tuner");

    // Shadow / disabled reset restores exact operator factor, and the env rate with it.
    load({{"xp_node", 60.0}});
    clear_dynamic();
    check(near(factor(Rate::XpNode), 60.0), "clear_dynamic restores operator factor");
    check(!tuner_owns(Rate::XpNode), "clear_dynamic releases xp_node");
    check(aoc::world::NodeExperience::scaled(100, 2) == 12000, "without the tuner: 100 x env 2 x operator 60");
    check(near(dynamic_factor(DynamicRate::CaravanHp), 1.0), "clear_dynamic resets CaravanHp to 1.0");
    check(near(dynamic_factor(DynamicRate::TurnInSaturation), 1.0), "clear_dynamic resets TurnInSaturation to 1.0");

    // Clean up global state.
    load({});
    clear_dynamic();
    std::puts("  [ok] combat-core invariance, shadow mode, tuner-alone composition, bounds clamping, reset");
}

void test_balance_config_file() {
    const auto resolved = resolve_test_config("balance.json");
    std::vector<std::string> warnings;
    bool missing = false;
    const auto cfg = aoc::balance::BalanceConfig::load(resolved.path, &warnings, &missing);
    check(!missing, "config/balance.json exists");
    check(warnings.empty(), "config/balance.json parses with zero warnings");
    if (!resolved.from_overlay) {
        check(!cfg.enabled, "standalone core config/balance.json ships disabled");
        aoc::balance::apply(cfg);
        check(!aoc::balance::enabled() && near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve), 1.0),
              "standalone core balance stub keeps retail 1.0");
        aoc::balance::reset();
        std::puts("  [ok] standalone core config/balance.json stub");
        return;
    }
    check(cfg.enabled, "config/balance.json ships enabled");
    check(near(cfg.player_damage_pve, 1.15), "player_damage_pve == 1.15");
    check(near(cfg.player_damage_pvp, 1.15), "player_damage_pvp == 1.15");
    check(near(cfg.creature_damage, 1.15), "creature_damage == 1.15");
    check(near(cfg.player_healing, 0.90), "player_healing == 0.90");
    check(near(cfg.ooc_health_regen, 2.25), "ooc_health_regen == 2.25");
    check(near(cfg.ooc_mana_regen, 1.80), "ooc_mana_regen == 1.80");
    check(near(cfg.salve_heal_mult, 1.45), "salve_heal_mult == 1.45");
    check(cfg.driver_defense_enabled && cfg.driver_defense_effect == "Caravan_DriverDefense",
          "caravan driver defense configured by name");
    check(cfg.part_mitigation_enabled, "caravan part mitigation enabled");
    check(near(cfg.caravan_road_speed_mult, 1.25), "caravan road speed mult == 1.25");
    check(near(cfg.caravan_mana_regen_per_second, 1.0), "caravan mana regen == 1.0/s");

    aoc::balance::apply(cfg);
    check(aoc::balance::is_salve_hit("Consumable_Salve_T1_Heal"), "salve prefix matches Consumable_Salve_*");
    check(!aoc::balance::is_salve_hit("Cleric_FlashCure_Heal"), "salve prefix rejects spells");

    // Flipping enabled=false restores exact retail (1.0 / off) without restart.
    auto disabled = cfg;
    disabled.enabled = false;
    aoc::balance::apply(disabled);
    check(near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve), 1.0), "disabled -> PvE 1.0");
    check(near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerHealing), 1.0), "disabled -> heal 1.0");
    check(!aoc::balance::caravan_driver_defense_enabled(), "disabled -> driver defense off");
    check(!aoc::balance::caravan_part_mitigation_enabled(), "disabled -> part mitigation off");
    check(near(aoc::balance::caravan_road_speed_mult(), 1.0), "disabled -> road speed 1.0");
    check(near(aoc::balance::caravan_mana_regen_per_second(), 0.0), "disabled -> mana regen 0.0");
    aoc::balance::reset();
    std::puts("  [ok] config/balance.json load, salve matcher, and live enabled=false reset");
}

void test_runtime_overrides_and_persistence() {
    const auto resolved = resolve_test_config("balance.json");
    auto bal_cfg = aoc::balance::BalanceConfig::load(resolved.path);
    if (!resolved.from_overlay) {
        bal_cfg.enabled = true;
        bal_cfg.player_damage_pve = 1.15;
    }
    aoc::balance::apply(bal_cfg);
    check(aoc::balance::enabled() && near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve), 1.15),
          "balance starts active from config");

    // Hot kill-switch overrides config even if config is re-applied on mtime reload.
    aoc::balance::set_runtime_enabled_override(false);
    check(!aoc::balance::enabled() && near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve), 1.0),
          "runtime override false immediately restores retail 1.0");
    aoc::balance::apply(bal_cfg);
    check(!aoc::balance::enabled(), "config re-apply respects active runtime override");

    // Clearing override immediately restores config defaults.
    aoc::balance::set_runtime_enabled_override(std::nullopt);
    check(aoc::balance::enabled() && near(aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePve), 1.15),
          "clearing runtime override restores config balance");

    // Dynamic auto-tuner runtime override clears applied factors immediately on OFF/Shadow and restores on Active.
    set_dynamic_config_defaults(true, DynamicMode::Active);
    DynamicSnapshot snap;
    snap.enabled = true;
    snap.mode = DynamicMode::Active;
    snap.computed_rates = {{"xp_node", 2.4}, {"caravan_hp", 0.92}, {"turn_in_saturation", 1.15}};
    snap.applied_rates = snap.computed_rates;
    publish_dynamic_snapshot(snap);
    set_dynamic({{"xp_node", 2.4}, {"caravan_hp", 0.92}, {"turn_in_saturation", 1.15}});
    check(near(factor(Rate::XpNode), 2.4) && near(dynamic_factor(DynamicRate::CaravanHp), 0.92),
          "active dynamic factors loaded");

    set_dynamic_runtime_override(false, std::nullopt);
    check(near(factor(Rate::XpNode), 1.0) && near(dynamic_factor(DynamicRate::CaravanHp), 1.0) &&
              near(dynamic_factor(DynamicRate::TurnInSaturation), 1.0),
          "runtime override OFF clears all dynamic factors immediately");

    set_dynamic_runtime_override(true, DynamicMode::Shadow);
    check(near(factor(Rate::XpNode), 1.0) && current_dynamic_snapshot().mode == DynamicMode::Shadow,
          "runtime override Shadow holds live dynamic factors at 1.0");

    set_dynamic_runtime_override(true, DynamicMode::Active);
    check(near(factor(Rate::XpNode), 2.4) && near(dynamic_factor(DynamicRate::CaravanHp), 0.92),
          "runtime override Active restores computed dynamic factors immediately");

    // B7 regression: stale background poll captured before tuning.set must NOT overwrite runtime override.
    const uint64_t stale_gen = dynamic_runtime_override().generation;
    set_dynamic_runtime_override(false, std::nullopt);
    check(dynamic_runtime_override().generation > stale_gen, "override toggle bumps dynamic_override.generation");
    DynamicSnapshot stale_snap = snap;
    stale_snap.applied_rates["xp_node"] = 9.0;
    check(!publish_dynamic_if_generation(stale_gen, {{"xp_node", 9.0}}, stale_snap).has_value(),
          "stale poll generation is rejected by publish_dynamic_if_generation");
    check(near(factor(Rate::XpNode), 1.0), "stale poll cannot clobber disabled runtime override");
    const uint64_t fresh_gen = dynamic_runtime_override().generation;
    set_dynamic_runtime_override(true, DynamicMode::Active);
    check(!publish_dynamic_if_generation(fresh_gen, {{"xp_node", 8.0}}, stale_snap).has_value(),
          "generation captured before re-enable is rejected");
    check(publish_dynamic_if_generation(dynamic_runtime_override().generation, {{"xp_node", 3.2}}, stale_snap).has_value(),
          "current generation publishes cleanly");
    check(near(factor(Rate::XpNode), 3.2), "fresh generation applied");

    // B9 / C16 regression: lock-free versioned salve & guard-break matchers refresh on apply() and honor cached ID.
    {
        auto b2 = bal_cfg;
        b2.salve_hit_prefixes = {"Custom_Salve_"};
        b2.guard_break_stun_enabled = true;
        b2.guard_break_stun_effect = "General_Guard_GuardBreak_Stun";
        aoc::balance::apply(b2);
        check(aoc::balance::is_salve_hit("Custom_Salve_T1") && !aoc::balance::is_salve_hit("Consumable_Salve_T1"),
              "is_salve_hit refreshes thread-local prefix cache on apply()");
        check(aoc::balance::is_guard_break_stun_effect(0x1234ULL, "General_Guard_GuardBreak_Stun"),
              "is_guard_break_stun_effect matches by name when ID cache is 0");
        aoc::balance::set_guard_break_stun_effect_id(0x9999ULL);
        check(aoc::balance::is_guard_break_stun_effect(0x9999ULL, "AnyName")
                  && !aoc::balance::is_guard_break_stun_effect(0x1234ULL, "General_Guard_GuardBreak_Stun"),
              "is_guard_break_stun_effect uses O(1) cached ID once populated");
    }

    // Atomic file persistence round-trip + cleanup when empty.
    const auto tmp = std::filesystem::temp_directory_path() / "aoc_test_tuning_override.json";
    aoc::balance::TuningOverrideFile out_ov;
    out_ov.balance_enabled = false;
    out_ov.dynamic_enabled = true;
    out_ov.dynamic_mode = "shadow";
    check(aoc::balance::save_tuning_override_file(tmp, out_ov), "save_tuning_override_file writes cleanly");
    aoc::balance::TuningOverrideFile loaded;
    check(aoc::balance::load_tuning_override_file(tmp, loaded), "load_tuning_override_file reads cleanly");
    check(loaded.balance_enabled == false && loaded.dynamic_enabled == true && loaded.dynamic_mode == "shadow",
          "override file round-trips all fields");
    check(aoc::balance::save_tuning_override_file(tmp, aoc::balance::TuningOverrideFile{}),
          "saving empty overrides removes the file");
    check(!std::filesystem::exists(tmp), "empty override file removed cleanly");

    set_dynamic_runtime_override(std::nullopt, std::nullopt);
    clear_dynamic();
    aoc::balance::reset();
    std::puts("  [ok] GM hot runtime overrides, instant kill-switch reset, and atomic file persistence");
}

}  // namespace

int main() {
    std::puts("test_dynamic_scaler:");
    test_log_interpolation();
    test_ema_and_fast_monotonicity();
    test_closed_loop_guard();
    test_combat_invariance_and_composition();
    test_balance_config_file();
    test_runtime_overrides_and_persistence();
    std::puts("test_dynamic_scaler: ALL PASSED");
    return 0;
}
