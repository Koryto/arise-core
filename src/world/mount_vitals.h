#pragma once
// A summoned mount's health: its sheet, what it has left, and its death
// (docs/mounts.md, "Health"). Pure, header-only; the sheet itself is
// computed from the design data by world/mount_sheet.h, and GameServer keeps
// one of these per mount item (`ActiveMount::vitals`, `mount_vitals_`).
//
// Retail's, from its data, its client and its captures:
//
// * A mount is a character with its own stat sheet. MaxHealth is
//   Mount_Base's `EvalCurve(Mount_Base_HP, level)` at the mount class's own
//   Blueprint level, x5 for the six live flying kinds and x0.5 for the
//   Scorpion Broodling (design/stat-initializers.json:2795-3006); its
//   HealthRegeneration is the rating / 250, x5 out of combat; its mitigation
//   1 - R / (R + 16000) (design/stat-definitions.json). The Raptor opens at
//   1179, the TerrorBird at 3572, the Dawnbreaker at 24375, a level 1 mount at
//   500 (retail opens; tools/mount_stats.py and config/mount-stats.json say
//   where each class's level and lists come from).
// * Its current Health is kept on its item (FItemInstance PersistedStats),
//   so a damaged mount comes back damaged, and a mount at 0 is dead: one
//   retail inventory holds a Wolf at Health 0 whose LockExpiration is exactly
//   600 s past its SynchronizedTimestamp (aoc_tank_mounts_20260203_222324 pkt
//   219).
// * At 0 the client's own server code (UMountComponent::OnMountDeath,
//   protocol-ref) puts the rider back on their character
//   (ForceReturnToCharacterOnServer), gives the body its DeathLifespan (5 s)
//   and takes it out of combat. Its self-revive cooldown is the item record's
//   MountSelfReviveCooldown, 600 s when empty -- every mount item's is --
//   clamped to [0, 3540] (APlayerCharacter::GetMountSelfReviveCooldown,
//   protocol-ref). A summon inside the lock is refused with "Mount is
//   currently dead. Cooldown ends in {0} minutes." (the client's own
//   strings); past it the mount is revived (HandleMountSummon, protocol-ref),
//   to its maximum as Health's `on_revive: set_max` says.
#include "features/live_rates/data/live_rates.h"
#include "protocol/wire/stat_int32_delta.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// The self-revive cooldown a mount item's empty MountSelfReviveCooldown
/// evaluates to (client protocol-ref, the evaluator's default at
/// protocol-ref), and the cap GetMountSelfReviveCooldown clamps it to
/// (protocol-ref).
inline constexpr double kMountReviveCooldownSeconds = 600.0;
inline constexpr double kMountReviveCooldownCapSeconds = 3540.0;

/// How long a struck mount counts as in combat for its own regeneration and
/// its CombatInfo's bInCombat. SEEN, measured on its stat updates: a ridden
/// TerrorBird's HealthRegeneration fell to its in-combat 7.144 at the two
/// hits on it and was back at 35.72 5.019 s and 5.282 s later
/// (aoc_tank_ability_rotation_20260203_165606, a92f2367, ch 7, pkts 6422 -> 6730,
/// 6845 -> 7207). Before that it read 35.72 at pkt 5955 and stayed there,
/// although its rider had been in combat for 17.5 s (since pkt 4803) and was
/// struck at pkts 5997, 6095 and 6129 before the mount's first hit at 6422:
/// the mount's combat is its own. (Its two exits fell on the rider's own
/// packets, because the same hits struck both, so that the mount leaves on its
/// own clock is INFERRED; its entry is SEEN to be its own.)
inline constexpr double kMountStruckSeconds = 5.0;

/// What a mount's sheet comes to, for its open, its blows and its
/// regeneration. `from_data` false is the one sheet every mount had before
/// the classes' data was read: the Raptor capture's level 10, 1179.
struct MountSheet {
    bool from_data = false;
    uint32_t level = 10;
    float max_health = 1179.0f;
    float regen_out_of_combat = 0.0f;   // HealthRegeneration per second, IsInCombat false
    float regen_in_combat = 0.0f;       // and true
    float physical_mitigation = 1.0f;   // the share of a blow that gets through
    float magical_mitigation = 1.0f;
    float stealth_level = 10.0f;
    float character_type = 1.1f;
    double death_lifespan = 5.0;
    // Every stat the sheet answers, by id, out of combat: what a creature's
    // blow reads of its target (`npc_damage`'s CharacterSnapshot).
    std::map<uint64_t, float> values;
    // The lists it was evaluated from, in the StatsComponent's order: what a
    // formula asked of the mount itself evaluates on (world/mount_sheet.h
    // `mount_sheet_input`; its fall, docs/fall-damage.md "Mounts").
    std::vector<std::string> stat_lists;
    // What the design data's expressions could not answer, for the log.
    std::vector<std::string> errors;
};

/// One mount item's health, as retail keeps it on the item: the current
/// Health, whether it is dead, and until when (unix seconds) it may not be
/// revived.
struct MountVitals {
    float health = 0.0f;
    float max = 0.0f;
    bool dead = false;
    int64_t lock_expiration = 0;
    // When it died (unix seconds), 0 alive: what its item's SynchronizedTimestamp says while the lock runs (retail's
    // dead Wolf: LockExpiration - 600, tank 0203 pkt 219; written at protocol-ref). Last, so an aggregate that names
    // the fields above in order still means what it did.
    int64_t died_at = 0;

    static MountVitals full(float max_health) { return {max_health, max_health, false, 0}; }

    /// A blow of `amount`: what came off. Nothing on a dead mount.
    float take(double amount) {
        if (dead || !(amount > 0)) return 0.0f;
        const float before = health;
        health = std::max(0.0f, health - static_cast<float>(amount));
        return before - health;
    }
    bool at_nothing() const { return !(health > 0.0f); }

    /// `seconds` of regeneration at `rate` per second; whether health moved.
    /// None while dead (Health's `regen_while_dead` false) or at its maximum.
    bool regenerate(double seconds, float rate) {
        if (dead || !(rate > 0) || !(seconds > 0) || health >= max) return false;
        health = std::min(max, health + static_cast<float>(rate * seconds));
        return true;
    }

    /// Brought to nothing at `now`: dead, and locked for the cooldown.
    void die(int64_t now, double cooldown_seconds = kMountReviveCooldownSeconds) {
        health = 0.0f;
        dead = true;
        died_at = now;
        const double seconds = std::clamp(cooldown_seconds, 0.0, kMountReviveCooldownCapSeconds);
        lock_expiration = now + static_cast<int64_t>(std::llround(seconds));
    }
    bool locked(int64_t now) const { return dead && now < lock_expiration; }
    int64_t seconds_left(int64_t now) const { return locked(now) ? lock_expiration - now : 0; }
    void revive() {
        dead = false;
        lock_expiration = 0;
        died_at = 0;
        health = max;
    }
};

/// The vitals a summon starts from: what the item kept (`stored`), held to
/// this sheet's maximum (ASSUMED: retail loads the item's stats into the new
/// mount and only then asks its health, HandleMountSummon; c6's stored 700
/// opened at 500), revived to the maximum once its lock is over; full when
/// the item kept nothing. Does not decide a refusal: `locked` does.
inline MountVitals summoned_vitals(const std::optional<MountVitals>& stored, float max_health, int64_t now,
                                   bool* revived = nullptr) {
    if (revived) *revived = false;
    if (!stored) return MountVitals::full(max_health);
    MountVitals out = *stored;
    out.max = max_health;
    out.health = std::min(out.health, max_health);
    if (out.dead && !out.locked(now)) {
        out.revive();
        if (revived) *revived = true;
    } else if (!out.dead && out.at_nothing()) {
        // Kept at nothing but never marked dead: what HandleMountSummon calls
        // unexpected and sets dead (its own log text); with no lock left, the
        // same summon revives it.
        out.revive();
        if (revived) *revived = true;
    }
    return out;
}

/// The client's own refusal, its four forms, as retail's server picks them
/// (AAoCPlayerController::ServerSummonMount_Implementation, protocol-ref, in
/// game client CL439850; SEEN): the seconds left are
/// CeilToInt(float(lock - now)) (protocol-ref-protocol-ref, constant -0.5 at
/// protocol-ref), said only when over 0 (protocol-ref); from 120 up, the whole
/// minutes left with the remainder dropped, "{0} minutes." (protocol-ref;
/// s / 60 truncated, protocol-ref-protocol-ref); from 60 to 119 "{0}
/// minute." (protocol-ref) with the same s / 60, which is 1
/// (protocol-ref-protocol-ref); from 2 to 59 "{0} seconds." (protocol-ref);
/// below 2 "second." (protocol-ref-protocol-ref). So 599 s is 9 minutes.
inline std::string mount_dead_text(int64_t seconds_left) {
    const int64_t seconds = std::max<int64_t>(0, seconds_left);
    const std::string prefix = "Mount is currently dead. Cooldown ends in ";
    if (seconds >= 120) return prefix + std::to_string(seconds / 60) + " minutes.";
    if (seconds >= 60) return prefix + std::to_string(seconds / 60) + " minute.";
    if (seconds >= 2) return prefix + std::to_string(seconds) + " seconds.";
    return prefix + std::to_string(seconds) + " second.";
}

// The mount open's stat rows (replication ids and records as every mount
// open carries them, mount_summon_raptor pkt 207).
inline constexpr uint64_t kMountHealthStat = 0x0000631f5cd65678ULL;
inline constexpr uint64_t kMountMaxHealthStat = 0x0000631f5d125679ULL;
inline constexpr uint64_t kMountStealthLevelStat = 0x5429e7c0562f018eULL;
inline constexpr uint64_t kMountCharacterTypeStat = 0x5429e594439b0079ULL;
inline constexpr uint32_t kMountHealthReplicationId = 17;

/// The open's nine rows for this sheet with `health` left: the rows every
/// mount was opened with, Health/MaxHealth and StealthLevel (CombatStats'
/// `GetCharacterLevel(GetInstigator())`, the mount's level in every retail
/// open) the sheet's own.
inline std::vector<aoc::wire::StatArrayItem> mount_open_stats(const MountSheet& sheet, float health,
                                                            float speed_mult = 1.0f) {
    return {
        {kMountHealthReplicationId, kMountHealthStat, health},
        {3, kMountMaxHealthStat, sheet.max_health},
        {18, 0x0000634d48455678ULL, 0.0f},   // Mana
        {6, 0x0000634d486d5679ULL, 1.0f},    // MaxMana
        {8, 0x00006357c09a5679ULL, static_cast<float>(live_rates::factor(live_rates::Rate::MoveMount) * speed_mult)},   // MoveSpeedMult: 1 x move_mount x `speed_mult` (mule cargo mult x item rarity factor)
        {10, 0x000063727e7656d0ULL, 1.0f},   // PhysicalPenetration
        {12, 0x000063727e7756e2ULL, 1.0f},   // MagicalPenetration
        {14, kMountStealthLevelStat, sheet.stealth_level},
        {16, kMountCharacterTypeStat, sheet.character_type},
    };
}

/// The one row a health change sends, on the same array the open filled.
inline std::vector<aoc::wire::StatArrayItem> mount_health_row(float health) {
    return {{kMountHealthReplicationId, kMountHealthStat, health}};
}

/// An open's rows with the Health row set to `health`: what a player who
/// starts watching a mount mid-ride is opened with (RemotePlayers).
inline void set_mount_health(std::vector<aoc::wire::StatArrayItem>& rows, float health) {
    for (auto& row : rows)
        if (row.record == kMountHealthStat) row.value = health;
}

/// Whether a hit whose ApplicableTypes is `applicable_types` can strike a
/// mount at all. Retail's hit gather adds a target only once the hit's
/// ApplicableTypes filter passes it (protocol-ref, required at protocol-ref;
/// SEEN): a mask of 0 passes anyone, bit 1 only an APlayerCharacter, bit 2
/// only an ANPCCharacter, bit 4 only an ABaseVehicle, and a mount is none of
/// them -- Mount_Base_C's super is BaseCharacter itself. That the retail
/// server runs the same filter on a creature's hits is INFERRED (the one
/// creature hit a capture shows on a mount, PlantMonster_Arcane_Blink_Hit,
/// is mask 0). config/mount-stats.json `typed_hits` names the 34 hits whose
/// mask is not 0 (tools/mount_hit_types.py).
inline bool hit_applies_to_mount(uint8_t applicable_types) { return applicable_types == 0; }

/// The kinds a mask names, for the log: "PC, NPC" for 3.
inline std::string applicable_type_names(uint8_t applicable_types) {
    std::string out;
    const auto add = [&](uint8_t bit, const char* name) {
        if (!(applicable_types & bit)) return;
        if (!out.empty()) out += ", ";
        out += name;
    };
    add(1, "PC");
    add(2, "NPC");
    add(4, "Vehicle");
    return out.empty() ? std::string("any") : out;
}

/// What a mount's health switches say (config/mount-stats.json `switches`).
struct MountSwitches {
    // A creature's area blow and its lingering zone reach a mount standing in
    // them, ridden or not, as they reach any character there: a mount opens
    // with its owner's alignments (design/character-relationships.json:2914).
    // A creature's single-target blow on a rider lands on the rider either way
    // (protocol observations metalworking_construction_crates: the mount's Health
    // never moves while its rider is struck).
    bool area_hits = true;
    // A creature notices a standing, unridden mount and fights it like anyone
    // (NOT retail-proven, so off): nothing in the captures shows it either way.
    bool target_standing_mounts = false;
    // A dead mount's item carries its LockExpiration and the death as its
    // SynchronizedTimestamp while the lock runs, and the backpack is sent
    // again at the death, so the bag shows retail's "Reviving" overlay and the
    // tooltip's countdown (items/item_locks.h; retail's dead Wolf, tank 0203
    // pkt 219). Off: no lock on the item and no re-send; the death, the 600 s
    // lock, the refusal and its callout stay.
    bool item_lock = true;
    // A ridden mount's own fall costs it health, priced by FallDamage on its
    // own sheet; the rider takes nothing (UMountComponent::TickComponent is
    // the fall tick's one caller, protocol-ref; docs/fall-damage.md "Mounts").
    // AOC_FALL_DAMAGE_OFF=1 turns every fall off, this one too.
    bool falls = true;
    // A mount also counts as in combat while its owner is on any creature's
    // hate map: this server's old rule. Off, as retail: the mount's combat is
    // its own, a blow on it in the last kMountStruckSeconds (a92f2367 ch 7).
    bool combat_with_owner = false;
    // A hit whose ApplicableTypes is not 0 does not strike a mount
    // (`hit_applies_to_mount`). Off: no type check, a typed hit reaches a
    // mount as any other does.
    bool applicable_types = true;
};

}  // namespace aoc::world
