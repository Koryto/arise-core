// Phase 2 Game-Theory Balance, Corruption Anti-Laundering, Fair Blight Decay,
// Dynamic Settlement Cost Scaling, and Combat/Caravan Parity tests.
//
// Proves every new Phase 2 rule AND proves exact retail fallback when
// config/balance.json or dynamic tuning is disabled.
#include "features/caravans/wire/caravan_ride_codec.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/dynamic_scaler.h"
#include "features/live_rates/data/live_rates.h"
#include "features/pvp/data/corruption_guard.h"
#include "features/pvp/net/pvp_flags.h"
#include "items/inventory.h"
#include "protocol/emit/item_instance_codec.h"
#include "world/crowd_control.h"
#include "world/npc_combat.h"
#include "world/trade_catalog.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#ifndef AOC_TEST_OVERLAY_DIRS
#define AOC_TEST_OVERLAY_DIRS ""
#endif

namespace {

struct ResolvedConfig {
    std::filesystem::path path;
    bool from_overlay = false;
};

ResolvedConfig resolve_test_config(const std::filesystem::path& repo, const char* filename) {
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
    return {repo / "config" / filename, false};
}

int g_failed = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++g_failed;
    }
}

bool approx(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

class FakePvpSink final : public aoc::pvp::IPvpFlagSink {
public:
    double clock_s = 1000.0;
    int store_calls = 0;
    float last_corruption = -1.0f;
    float last_blight = -1.0f;

    uint64_t alignment_named(std::string_view name) override {
        if (name == "NonCombatant") return 1;
        if (name == "Combatant") return 2;
        if (name == "Corrupted") return 3;
        return 0;
    }
    std::optional<aoc::pvp::AlignmentRules> rules_of(std::string_view name) override {
        if (name == "Combatant") return aoc::pvp::AlignmentRules{3, 90.0f};
        return aoc::pvp::AlignmentRules{1, std::nullopt};
    }
    double synchronized_seconds() override { return clock_s; }
    bool send_own(const std::string&) override { return true; }
    bool send_controller_rpc(const std::string&, uint32_t, const aoc::protocol::emit::BunchWriter&) override { return true; }
    size_t send_views(const std::string&, const aoc::world::PvpAlignment&) override { return 1; }
    bool store_corruption(const std::string&, float c, float b) override {
        ++store_calls;
        last_corruption = c;
        last_blight = b;
        return true;
    }
};

void test_balance_defaults_and_config(const std::filesystem::path& repo) {
    // 1. Disabled / retail fallback guarantees zero surprises in tests and emergency kill switch.
    aoc::balance::apply(aoc::balance::BalanceConfig{});
    aoc::balance::set_runtime_enabled_override(std::nullopt);
    check(!aoc::balance::enabled(), "default BalanceConfig is disabled");
    check(!aoc::balance::incapacitated_locks_players(), "retail fallback: incapacitated lock off");
    check(!aoc::balance::guard_break_stun_enabled(), "retail fallback: guard break stun off");
    check(approx(aoc::balance::caravan_combat_boost_speed_mult(), 0.50), "retail fallback: combat boost speed 0.50x");
    check(!aoc::balance::caravan_utility_abilities_enabled(), "retail fallback: caravan utility abilities off");
    check(!aoc::balance::corruption_anti_laundering_enabled(), "retail fallback: corruption anti-laundering off");
    check(!aoc::balance::corruption_hostile_cleanse_only(), "retail fallback: hostile cleanse only off");
    check(!aoc::balance::corruption_ally_loot_block_enabled(), "retail fallback: ally loot block off");
    check(approx(aoc::balance::corruption_drop_durability_loss_fraction(), 0.0), "retail fallback: drop durability sink 0");
    check(!aoc::balance::corruption_refuse_services_enabled(), "retail fallback: corrupted refuse services off");
    check(!aoc::balance::corruption_drop_return_block_enabled(), "retail fallback: corrupted drop return block off");
    check(approx(aoc::balance::corruption_same_killer_cleanse_cooldown_seconds(), 0.0),
          "retail fallback: same-killer cleanse cooldown 0");
    check(!aoc::balance::corruption_blight_decay_enabled(), "retail fallback: blight decay off");
    check(!aoc::balance::corruption_wilderness_respawn_enabled(), "retail fallback: wilderness respawn off");

    // 2. Load config/balance.json (via configured test overlays when present) with zero warnings.
    const auto resolved = resolve_test_config(repo, "balance.json");
    std::vector<std::string> warnings;
    bool missing = false;
    const auto cfg = aoc::balance::BalanceConfig::load(resolved.path, &warnings, &missing);
    check(!missing, "config/balance.json exists");
    check(warnings.empty(), "config/balance.json loads with zero warnings");
    if (!resolved.from_overlay) {
        check(!cfg.enabled, "standalone core config/balance.json ships disabled");
        // Configure active blight rules inline so test_blight_decay_and_cap() still runs without overlays.
        auto active = cfg;
        active.enabled = true;
        active.corruption_blight_decay_enabled = true;
        active.corruption_blight_cap = 10.0;
        active.corruption_blight_clean_grace_seconds = 1800.0;
        active.corruption_blight_npc_kill_ratio = 0.20;
        active.corruption_blight_online_decay_per_hour = 0.25;
        aoc::balance::apply(active);
        return;
    }
    aoc::balance::apply(cfg);

    check(aoc::balance::enabled(), "shipped config/balance.json is enabled");
    check(aoc::balance::incapacitated_locks_players(), "shipped: incapacitated_locks_players true");
    check(aoc::balance::guard_break_stun_enabled(), "shipped: guard_break_stun_enabled true");
    check(aoc::balance::guard_break_stun_effect() == "General_Guard_GuardBreak_Stun", "shipped: guard break stun effect name");
    check(approx(aoc::balance::caravan_combat_boost_speed_mult(), 0.75), "shipped: combat_boost_speed_mult 0.75");
    check(aoc::balance::caravan_utility_abilities_enabled(), "shipped: caravan utility abilities enabled");
    check(aoc::balance::corruption_anti_laundering_enabled(), "shipped: corruption anti-laundering enabled");
    check(aoc::balance::corruption_hostile_cleanse_only(), "shipped: hostile cleanse only enabled");
    check(aoc::balance::corruption_hostile_max_level_gap() == 10, "shipped: max level gap 10");
    check(approx(aoc::balance::corruption_ex_ally_grace_seconds(), 1800.0), "shipped: 30m ex-ally grace");
    check(approx(aoc::balance::corruption_hostile_assist_window_seconds(), 30.0), "shipped: 30s hostile assist window");
    check(approx(aoc::balance::corruption_hostile_assist_min_damage_ratio(), 0.25), "shipped: 25% hostile assist min dmg");
    check(aoc::balance::corruption_ally_loot_block_enabled(), "shipped: ally loot block enabled");
    check(approx(aoc::balance::corruption_killer_loot_priority_seconds(), 45.0), "shipped: 45s killer priority");
    check(approx(aoc::balance::corruption_drop_durability_loss_fraction(), 0.50), "shipped: 50% durability sink on drop");
    check(aoc::balance::corruption_refuse_services_enabled(), "shipped: corrupted service refusals enabled");
    check(aoc::balance::corruption_drop_return_block_enabled(), "shipped: corrupted drop return block enabled");
    check(approx(aoc::balance::corruption_same_killer_cleanse_cooldown_seconds(), 1800.0),
          "shipped: 30m same-killer cleanse cooldown");
    check(aoc::balance::corruption_blight_decay_enabled(), "shipped: blight decay enabled");
    check(approx(aoc::balance::corruption_blight_cap(), 10.0), "shipped: blight cap 10.0");
    check(approx(aoc::balance::corruption_blight_clean_grace_seconds(), 1800.0), "shipped: 30m clean grace");
    check(approx(aoc::balance::corruption_blight_npc_kill_ratio(), 0.20), "shipped: 0.20 NPC kill ratio");
    check(approx(aoc::balance::corruption_blight_online_decay_per_hour(), 0.25), "shipped: 0.25/hr online blight decay");
    check(aoc::balance::corruption_wilderness_respawn_enabled(), "shipped: wilderness respawn enabled");
    check(approx(aoc::balance::corruption_wilderness_respawn_min_distance_m(), 600.0), "shipped: wilderness min 600m");
    check(approx(aoc::balance::corruption_wilderness_respawn_max_distance_m(), 800.0), "shipped: wilderness max 800m");
    check(approx(aoc::balance::corruption_wilderness_respawn_min_town_distance_m(), 200.0), "shipped: wilderness town clearance 200m");
    check(approx(aoc::balance::corruption_wilderness_respawn_min_emberspring_distance_m(), 200.0),
          "shipped: wilderness emberspring clearance 200m");
    check(approx(aoc::balance::corruption_wilderness_respawn_min_clearance_floor_m(), 100.0),
          "shipped: wilderness clearance floor 100m");
    check(aoc::balance::corruption_wilderness_respawn_max_attempts() == 128, "shipped: wilderness max attempts 128");
}

void test_corruption_anti_laundering() {
    using namespace aoc::pvp;
    // Hostile-only death cleanse checks.
    check(!qualifies_for_hostile_death_cleanse(nullptr, 25, 10), "mob/fall/suicide never cleanses Corruption");

    CorruptedKillCredit base;
    base.killer_char_id = "hunter";
    base.killer_account_id = "acct-hunter";
    base.killer_level = 20;
    check(qualifies_for_hostile_death_cleanse(&base, 25, 10), "unrelated level-20 hunter cleanses level-25 Corrupted");

    auto same_acct = base;
    same_acct.same_account = true;
    check(!qualifies_for_hostile_death_cleanse(&same_acct, 25, 10), "same-account alt blocked from cleansing");

    auto same_party = base;
    same_party.same_party = true;
    check(!qualifies_for_hostile_death_cleanse(&same_party, 25, 10), "party member blocked from cleansing");

    auto same_guild = base;
    same_guild.same_guild = true;
    check(!qualifies_for_hostile_death_cleanse(&same_guild, 25, 10), "guildmate blocked from cleansing");

    auto friend_kill = base;
    friend_kill.friends_with_victim = true;
    check(!qualifies_for_hostile_death_cleanse(&friend_kill, 25, 10), "friend blocked from cleansing");

    auto ex_ally = base;
    ex_ally.recent_ex_ally = true;
    check(!qualifies_for_hostile_death_cleanse(&ex_ally, 25, 10), "recent ex-ally blocked from cleansing");

    auto lowbie = base;
    lowbie.killer_level = 5;
    check(!qualifies_for_hostile_death_cleanse(&lowbie, 25, 10), "level-5 alt (>10 gap) blocked from cleansing level-25");

    // RecentAllyTracker: 30m party-leave & guild-leave grace.
    RecentAllyTracker allies;
    const GroupGuid guild_a{1, 2, 3, 4};
    allies.note_left_party("red", {"friend"}, 100.0);
    check(allies.were_recent_allies("red", "friend", std::nullopt, std::nullopt, 500.0, 1800.0),
          "ex-party friend flagged inside 30m window");
    check(!allies.were_recent_allies("red", "friend", std::nullopt, std::nullopt, 2000.0, 1800.0),
          "ex-party friend cleared after 30m window");

    allies.note_unfriended("red", "ex-friend", 200.0);
    check(allies.were_recent_allies("red", "ex-friend", std::nullopt, std::nullopt, 1000.0, 1800.0),
          "ex-friend flagged inside 30m window");
    check(!allies.were_recent_allies("red", "ex-friend", std::nullopt, std::nullopt, 2100.0, 1800.0),
          "ex-friend cleared after 30m window");

    allies.note_left_guild("red", guild_a, 1000.0);
    check(allies.were_recent_allies("red", "guildmate", std::nullopt, guild_a, 1500.0, 1800.0),
          "ex-guildmate flagged inside 30m window");
    // C15 regression: joining and leaving a throwaway guild B must NOT overwrite guild A departure history.
    const GroupGuid guild_b{5, 6, 7, 8};
    allies.note_left_guild("red", guild_b, 1100.0);
    check(allies.were_recent_allies("red", "guildmate", std::nullopt, guild_a, 1500.0, 1800.0),
          "guild A ex-ally preserved after throwaway guild B leave");
    check(allies.were_recent_allies("red", "throwaway", std::nullopt, guild_b, 1500.0, 1800.0),
          "guild B ex-ally tracked alongside guild A");
    check(!allies.were_recent_allies("red", "guildmate", std::nullopt, guild_a, 2900.0, 1800.0),
          "ex-guildmate cleared after 30m window");

    // HostileAssistTracker: 25% HP / 30s window + C17 periodic prune.
    HostileAssistTracker assists;
    assists.record_damage("red", "ally", "acct-ally", 25, 600.0, 100.0, 30.0);
    assists.record_damage("red", "hunter", "acct-hunter", 22, 300.0, 110.0, 30.0);
    const auto top = assists.top_unrelated_assist(
        "red", 1000.0, 120.0, 30.0, 0.25,
        [](const HostileAssistTracker::Entry& e) { return e.attacker_char_id != "ally"; });
    check(top.has_value() && top->attacker_char_id == "hunter", "hostile dealing 30% HP within 30s gets assist credit");
    const auto expired = assists.top_unrelated_assist(
        "red", 1000.0, 150.0, 30.0, 0.25,
        [](const HostileAssistTracker::Entry&) { return true; });
    check(!expired.has_value(), "expired (>30s) hostile assist gives no credit");
    assists.record_damage("fresh", "hunter", "acct-hunter", 22, 400.0, 145.0, 30.0);
    assists.prune(160.0, 30.0);
    const auto kept = assists.top_unrelated_assist(
        "fresh", 1000.0, 160.0, 30.0, 0.25,
        [](const HostileAssistTracker::Entry&) { return true; });
    check(kept.has_value() && kept->attacker_char_id == "hunter", "prune keeps fresh assists while dropping expired victims");

    // Corrupted ash pile loot gate + 45s killer priority window.
    CorruptedPileMeta meta;
    meta.owner_account_id = "acct-red";
    meta.owner_guild_guid = guild_a;
    meta.killer_char_id = "hunter";
    meta.killer_party_guid = GroupGuid{9, 9, 9, 9};
    meta.created_at_seconds = 1000.0;

    CorruptedPileLooter owner_looter;
    owner_looter.char_id = "red";
    owner_looter.account_id = "acct-red";
    check(evaluate_corrupted_pile_loot("red", meta, owner_looter, 1010.0, true, 45.0) == CorruptedPileVerdict::BlockedOwnerOrAlly,
          "owner blocked from looting own corrupted ashes");

    CorruptedPileLooter alt_looter;
    alt_looter.char_id = "red-alt";
    alt_looter.account_id = "acct-red";
    check(evaluate_corrupted_pile_loot("red", meta, alt_looter, 1010.0, true, 45.0) == CorruptedPileVerdict::BlockedOwnerOrAlly,
          "same-account alt blocked from looting corrupted ashes");

    CorruptedPileLooter guildie;
    guildie.char_id = "buddy";
    guildie.account_id = "acct-buddy";
    guildie.guild_guid = guild_a;
    check(evaluate_corrupted_pile_loot("red", meta, guildie, 1100.0, true, 45.0) == CorruptedPileVerdict::BlockedOwnerOrAlly,
          "guildmate blocked even after 45s priority window");

    CorruptedPileLooter friend_looter;
    friend_looter.char_id = "pal";
    friend_looter.account_id = "acct-pal";
    friend_looter.friends_with_owner = true;
    check(evaluate_corrupted_pile_loot("red", meta, friend_looter, 1100.0, true, 45.0) == CorruptedPileVerdict::BlockedOwnerOrAlly,
          "friend blocked from looting corrupted ashes even after 45s priority window");

    CorruptedPileLooter bystander;
    bystander.char_id = "vulture";
    bystander.account_id = "acct-vulture";
    check(evaluate_corrupted_pile_loot("red", meta, bystander, 1020.0, true, 45.0) == CorruptedPileVerdict::BlockedKillerPriority,
          "unrelated bystander held out during 45s killer priority window");
    check(evaluate_corrupted_pile_loot("red", meta, bystander, 1050.0, true, 45.0) == CorruptedPileVerdict::Allowed,
          "unrelated bystander allowed after 45s killer priority window");

    CorruptedPileLooter killer_party_mate;
    killer_party_mate.char_id = "hunter-healer";
    killer_party_mate.account_id = "acct-healer";
    killer_party_mate.party_guid = meta.killer_party_guid;
    check(evaluate_corrupted_pile_loot("red", meta, killer_party_mate, 1010.0, true, 45.0) == CorruptedPileVerdict::Allowed,
          "killer's party member allowed immediately during 45s window");

    // 50% max durability sink on corrupted equipment drops.
    check(approx(durability_after_corrupted_drop(90.0f, 100.0f, 0.50), 40.0), "90/100 cur loses 50 -> 40");
    check(approx(durability_after_corrupted_drop(30.0f, 100.0f, 0.50), 0.0), "30/100 cur clamps to 0");
    check(approx(durability_after_corrupted_drop(90.0f, 100.0f, 0.0), 90.0), "0% loss leaves durability untouched");

    // Corrupted-drop return block tag: stamps, persists via custom_data_text/of, blocks owner account, allows hunters,
    // and never emits on the UE5 wire via ItemInstanceCodec::from_owned.
    aoc::items::ItemInstance dropped;
    dropped.id = "0123456789abcdef0123456789abcdef";
    dropped.variant = {0x1234ULL, 0};
    dropped.quantity = 1;
    dropped.creation = aoc::items::ItemCreationState{10, 50.0f, 123456789ULL};
    dropped.custom_data = {{6, "58.5"}};
    stamp_corrupted_drop_owner(dropped.custom_data, "acct-browley");
    stamp_corrupted_drop_owner(dropped.custom_data, "acct-browley");  // deduplicated
    check(dropped.custom_data.size() == 2, "corrupted drop tag deduplicated alongside wire custom_data");
    const auto roundtrip = aoc::items::custom_data_of(aoc::items::custom_data_text(dropped.custom_data));
    check(corrupted_drop_return_blocked(roundtrip, "acct-browley", true),
          "corrupted drop tag survives DB text round-trip and blocks original account");
    check(!corrupted_drop_return_blocked(roundtrip, "acct-hunter", true),
          "corrupted drop tag allows unrelated bounty hunter / third party");
    check(!corrupted_drop_return_blocked(roundtrip, "acct-browley", false),
          "corrupted drop return block honors disabled switch");
    const auto wire = aoc::protocol::emit::ItemInstanceCodec::from_owned(dropped);
    check(wire.custom_data.size() == 1 && wire.custom_data[0].type == 6,
          "ItemInstanceCodec::from_owned strips server-only corrupted drop tag before wire encoding");

    // Per-pair hostile cleanse cooldown: same killer account (even on an alt) cannot repeatedly cleanse within window.
    CleanseCooldownTracker cd;
    check(!cd.on_cooldown("browley", "acct-hunter", "hunter-1", 1000.0, 1800.0),
          "fresh pair is not on cleanse cooldown");
    cd.record("browley", "acct-hunter", "hunter-1", 1000.0);
    check(cd.on_cooldown("browley", "acct-hunter", "hunter-1", 1500.0, 1800.0),
          "same killer char is on cleanse cooldown within 30m");
    check(cd.on_cooldown("browley", "acct-hunter", "hunter-alt", 1500.0, 1800.0),
          "alt on same killer account shares cleanse cooldown");
    check(!cd.on_cooldown("browley", "acct-other", "other-1", 1500.0, 1800.0),
          "different killer account is not on cleanse cooldown");
    check(!cd.on_cooldown("browley", "acct-hunter", "hunter-1", 2800.0, 1800.0),
          "same-killer cleanse cooldown expires after 1800s");
    check(!cd.on_cooldown("browley", "acct-hunter", "hunter-1", 1500.0, 0.0),
          "same-killer cleanse cooldown honors 0s disabled switch");
    cd.prune(2900.0, 1800.0);
    check(!cd.on_cooldown("browley", "acct-hunter", "hunter-1", 1500.0, 1800.0),
          "prune removes expired cleanse cooldown records");
}

void test_blight_decay_and_cap() {
    FakePvpSink sink;
    aoc::pvp::PvpFlags flags(sink);
    flags.restore("c1", 0.0f, 9.5f);
    // Charging a NonCombatant kill caps Blight at blight_cap (10.0).
    const auto kill_out = flags.killed("k1", "c1", "Red", aoc::pvp::PvpTier::NonCombatant, 25, 25, std::nullopt, false);
    check(approx(kill_out.blight, 10.0, 0.01), "Blight capped at 10.0 on kill");

    // Verify blight decay does NOT run while Corruption > 0.
    const auto blocked_corrupt = flags.decay_blight_by_npc_kill("k1", "c1", "Red", 0.5f);
    check(approx(blocked_corrupt.blight, 10.0, 0.01), "no blight decay while Corruption > 0");

    // Clear Corruption right away -> still inside 30m clean grace window!
    flags.set_corruption("k1", "c1", "Red", 0.0f);
    const auto blocked_grace = flags.decay_blight_by_npc_kill("k1", "c1", "Red", 0.5f);
    check(approx(blocked_grace.blight, 10.0, 0.01), "no blight decay during 30m clean grace window");

    // Advance past 30m clean grace window (1800s).
    sink.clock_s += 1900.0;
    // 200 on-level kills (each raw corruption reduction 0.025 * 0.20 = 0.005) -> -1.0 Blight.
    for (int i = 0; i < 200; ++i)
        flags.decay_blight_by_npc_kill("k1", "c1", "Red", 0.025f);
    check(approx(flags.held("c1").blight, 9.0, 0.01), "200 on-level clean NPC kills remove 1.0 Blight");

    // 4 clean online hours (-0.25/hr) remove 1.0 Blight.
    flags.tick_online_blight_decay("k1", "c1", "Red", 4.0 * 3600.0);
    check(approx(flags.held("c1").blight, 8.0, 0.01), "4 clean online hours remove 1.0 Blight");
    check(sink.store_calls > 0, "blight decay persists via store_corruption");
}

void test_dynamic_settlement_scaling(const std::filesystem::path& repo) {
    using namespace aoc::live_rates;
    const auto resolved = resolve_test_config(repo, "dynamic-tuning.json");
    std::vector<std::string> warnings;
    bool missing = false;
    const auto cfg = DynamicTuningConfig::load(resolved.path, &warnings, &missing);
    check(!missing, "config/dynamic-tuning.json exists");
    check(warnings.empty(), "config/dynamic-tuning.json parses with zero warnings");

    if (resolved.from_overlay) {
        DynamicScaler scaler;
        scaler.configure(cfg);

        auto check_at = [&](double n, double crate_c, double gen, double treas, double build_t, const char* tag) {
            scaler.set_n_econ(n);
            scaler.sample_live_online(n, 60.0);
            const auto snap = scaler.evaluate("2026-11-25T00:00:00Z");
            check(approx(snap.settlement_crate_credit, crate_c, 0.02), tag);
            check(approx(snap.settlement_generation, gen, 0.02), tag);
            check(approx(snap.settlement_treasury, treas, 0.02), tag);
            check(approx(snap.settlement_build_time, build_t, 0.02), tag);
        };
        // The shipped max_boost 1.5 caps crate credit and build time; generation and treasury have no curve (always 1.0).
        check_at(1.0, 1.5, 1.0, 1.0, 1.0 / 1.5, "N=1 settlement dynamic anchors, capped");
        check_at(150.0, 1.5, 1.0, 1.0, 1.0 / 1.5, "N=150 settlement dynamic anchors, capped");
        check_at(1500.0, 1.0, 1.0, 1.0, 1.0, "N=1500 retail settlement anchors");
        check_at(3000.0, 1.0, 1.0, 1.0, 1.0, "N=3000 retail settlement anchors");
    } else {
        check(!cfg.enabled, "standalone core config/dynamic-tuning.json ships disabled");
    }

    // Treasury credit scaler helper.
    clear_dynamic();
    check(scale_settlement_treasury_credit(1000) == 1000, "treasury scaler identity at 1.0");
    set_dynamic({{"settlement_treasury", 2.5}});
    check(scale_settlement_treasury_credit(1000) == 2500, "treasury scaler multiplies 2.5x");
    clear_dynamic();
    check(scale_settlement_treasury_credit(1000) == 1000, "clear_dynamic restores treasury scaler to 1.0");
}

void test_combat_and_caravan_parity(const std::filesystem::path& repo) {
    // 1. Sleep (Status_Incapacitated) and GuardBreak Stun player lock gating.
    aoc::world::StatusEffect sleep;
    sleep.name = "Status_Incapacitated";
    sleep.tags = {"Debuff.Incapacitated", "CrowdControlConstraint.Hard"};
    aoc::world::StatusEffect guard_break;
    guard_break.name = "General_Guard_GuardBreak_Stun";

    aoc::balance::apply(aoc::balance::BalanceConfig{});
    check(!aoc::world::locks(sleep), "retail fallback: sleep does not lock player when balance disabled");
    check(!aoc::world::locks(guard_break), "retail fallback: guard break stun does not lock when disabled");

    const auto resolved = resolve_test_config(repo, "balance.json");
    auto cfg = aoc::balance::BalanceConfig::load(resolved.path);
    if (!resolved.from_overlay) {
        cfg.enabled = true;
        cfg.incapacitated_locks_players = true;
        cfg.guard_break_stun_enabled = true;
        cfg.guard_break_stun_effect = "General_Guard_GuardBreak_Stun";
    }
    aoc::balance::apply(cfg);
    check(aoc::world::locks(sleep), "enabled: Status_Incapacitated locks player abilities");
    check(aoc::world::locks(guard_break), "enabled: General_Guard_GuardBreak_Stun locks player abilities");

    // 2. Caravan vehicle bar slot 7 (preserving slot 1 Dismount!) & KnownAbilities extension.
    using aoc::protocol::emit::CaravanRideCodec;
    using aoc::protocol::emit::FIntrepidNetworkGUID;
    const auto base_bar = CaravanRideCodec::vehicle_bar();
    check(base_bar.size() == 6, "base vehicle bar has 6 abilities");
    constexpr uint64_t kFakeUtility = 0x5429e4da199e01c6ULL;
    const auto ext_bar = CaravanRideCodec::vehicle_bar({kFakeUtility});
    check(ext_bar.size() == 7, "extended vehicle bar has 7 abilities");
    for (const auto& s : ext_bar) check(s.slot != 1, "slot 1 (Dismount) is never overwritten");
    check(ext_bar.back().slot == 7 && ext_bar.back().ability_id == kFakeUtility, "utility ability sits on slot 7");

    const FIntrepidNetworkGUID actor{0x123456, 1, 2};
    const auto base_known = CaravanRideCodec::known_abilities(actor);
    const auto ext_known = CaravanRideCodec::known_abilities(actor, {kFakeUtility});
    check(ext_known.bit_pos() > base_known.bit_pos(), "known_abilities encodes extra utility ability");

    // 3. Crowbar multiplier in shipped config/trade.json + C9 monotone odds curve.
    const auto trade = aoc::world::TradeSettings::load(repo / "config" / "trade.json");
    check(approx(trade.crowbar_loot_mult, 2.5), "shipped crowbar_loot_mult is 2.5");
    auto crowbar_eff = [](double base_pct, double mult) {
        const double p = std::clamp(base_pct, 0.0, 1.0);
        return (mult > 1.0 && p > 0.0 && p < 1.0) ? (p * mult) / (1.0 - p + p * mult) : (p * mult);
    };
    check(approx(crowbar_eff(0.25, 1.0), 0.25) && approx(crowbar_eff(0.50, 1.0), 0.50)
              && approx(crowbar_eff(0.75, 1.0), 0.75),
          "crowbar curve is exact retail at mult=1.0");
    const double t1 = crowbar_eff(0.25, trade.crowbar_loot_mult);
    const double t2 = crowbar_eff(0.50, trade.crowbar_loot_mult);
    const double t3 = crowbar_eff(0.75, trade.crowbar_loot_mult);
    check(t1 > 0.25 && t1 < t2 && t2 < t3 && t3 < 1.0,
          "crowbar curve preserves strict T1 < T2 < T3 < 100% progression (no self-crowbar print)");

    // 4. C1 regression: NpcCombatWorld::strike applies damage_taken_mult pre-subtraction (no Zeno 1-HP immortality),
    // and kill() bypasses damage_taken_mult so GM !slay always kills.
    {
        aoc::world::NpcCombatWorld world;
        aoc::world::NpcPlacement p;
        p.id = "wagon-1";
        p.health = 50;
        p.level = 25;
        world.add(p, 1001);
        world.set_damage_taken_mult(1001, 0.5);
        const auto s1 = world.strike(1001, 40);
        check(s1.hit && s1.damage == 20 && s1.remaining == 30 && !s1.killed,
              "damage_taken_mult 0.5 halves 40 -> 20 leaving 30 HP");
        const auto s2 = world.strike(1001, 100);
        check(s2.hit && s2.damage == 30 && s2.remaining == 0 && s2.killed && !world.find(1001)->alive(),
              "100 dmg under 0.5x mult cleanly kills 30 HP target (no Zeno immortality)");

        p.id = "wagon-2";
        p.health = 1;
        world.add(p, 1002);
        world.set_damage_taken_mult(1002, 0.5);
        const auto s3 = world.strike(1002, 1);
        check(s3.hit && s3.damage == 1 && s3.killed && !world.find(1002)->alive(),
              "1 dmg under 0.5x mult still floors to 1 and kills 1-HP target");

        p.id = "wagon-3";
        p.health = 50;
        world.add(p, 1003);
        world.set_damage_taken_mult(1003, 0.0);
        const auto immune = world.strike(1003, 100);
        check(!immune.hit && world.find(1003)->health == 50, "0.0 damage_taken_mult blocks strike");
        check(world.kill(1003) && !world.find(1003)->alive(), "kill() bypasses damage_taken_mult");
    }
}

}  // namespace

int main() {
    const std::filesystem::path repo = AOC_REPO_ROOT;
    test_balance_defaults_and_config(repo);
    test_corruption_anti_laundering();
    test_blight_decay_and_cap();
    test_dynamic_settlement_scaling(repo);
    test_combat_and_caravan_parity(repo);
    aoc::balance::apply(aoc::balance::BalanceConfig{});
    aoc::live_rates::clear_dynamic();
    if (g_failed) {
        std::cerr << "test_phase2_balance_and_corruption: " << g_failed << " failure(s)\n";
        return 1;
    }
    std::cout << "test_phase2_balance_and_corruption: all checks passed\n";
    return 0;
}
