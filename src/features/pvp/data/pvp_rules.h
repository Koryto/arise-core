#pragma once
// Runtime-loaded PvP & Corruption design rules (design/pvp-rules.json):
// - PvpForceFlagEffectId (AOC/Config/DefaultCombat.ini, General_PVPForceFlag)
// - Corruption_1 .. Corruption_5 effect IDs (design/effect-records.json)
// - GameStatProfile 0x636A8AD25678 kill/death Corruption & Blight formula parameters
#include <cstdint>
#include <filesystem>
#include <vector>

namespace aoc::pvp {

struct CorruptionRuleParams {
    int64_t level_gap = 5;
    double corruption_per_level = 0.2;
    double blight_per_level = 0.1;
    double blight_weight = 0.5;
    double minimum_reduction = 2.0;
    double reduction_share = 0.5;
    double remainder = 1.0;
    double avg_kills_per_redux = 40.0;
    float owned_creature_kill_corruption = 1.0f;
};

struct PvpRules {
    uint64_t pvp_force_flag_effect_id = 0;
    std::vector<uint64_t> corruption_tier_effect_ids;
    CorruptionRuleParams corruption;
};

/// Loads design/pvp-rules.json from `path` and installs it as the active process rules.
/// Throws std::runtime_error if the file cannot be read or is malformed.
const PvpRules& load_pvp_rules(const std::filesystem::path& path);

/// Resets the cached rules so the next `pvp_rules()` call resolves design/pvp-rules.json fresh.
void reset_pvp_rules();

/// The active PvP rules, lazily loaded from design/pvp-rules.json on first use.
const PvpRules& pvp_rules();

}  // namespace aoc::pvp
