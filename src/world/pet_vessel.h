#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include "protocol/wire/stat_int32_delta.h"
#include "world/combat_clock.h"
#include "world/move_speed_mult.h"
#include "world/pet_automation.h"

namespace aoc::world {

/// A summoned pet's own pools. SummonerPet_Base inherits its owner's maxima,
/// then its family initializer scales them. A summon starts full; later
/// maximum changes preserve current amounts and clamp them on shrink.
struct PetPools {
    float health = 0, max_health = 0, mana = 0, max_mana = 0;
    /// The owner's Summoner_Essence, shown on the pet (`pet_shown_essence`).
    float essence = 0;
    /// Temporary health shield on the pet (e.g. Guardian Brace).
    float temp_health = 0;
    /// Its original grant, retained as the float-array Base while Value is spent.
    float temp_health_base = 0;
    /// Health at the last regeneration step: a fall since then is a blow taken
    /// (`note_pet_blows`). Negative until the first step.
    float health_seen = -1;
    /// LastInCombatTime of the pet itself (InCombatTimer after its last blow taken).
    CombatTimer struck;
};

/// Summoner_Essence's stat record (stat-definitions.json).
inline constexpr uint64_t kSummonerEssenceStat = 0x5429e83087f63c16ULL;
/// TempHealth's stat record (stat-definitions.json).
inline constexpr uint64_t kTempHealthStat = 0x5429e401e1d60000ULL;
/// effect-records.json: Summoner_Pet_Guardian_Brace (infinite record; montage removes it).
inline constexpr uint64_t kGuardianBraceEffect = 0x5429e8dbb7f30002ULL;

/// What the pet shows of its owner's Summoner_Essence: whole points, as every
/// kit requirement asks a whole number (Taunt >= 15, Stomp >= 30, Brace >= 40).
/// A pet-bar button is evaluated with the pet as GetOwner(), and its kit's
/// `hasCost` reads `GetStat(GetOwner(), Essence)` before
/// `GetStat(GetCreatureOwner(GetOwner()), Essence)`. The second never resolved
/// on the client (AOC.log: `get_stat_by_actor(): Error, invalid actor`), so
/// every kit button with a price stayed grey while StanceSwap, which has none,
/// lit (Summoner pass round 25). The pet carrying the number answers the first.
inline float pet_shown_essence(float owner_essence) {
    return owner_essence > 0 ? static_cast<float>(static_cast<int32_t>(owner_essence)) : 0.0f;
}

/// What a Vessel took off the pet, for the owner. `effect-records.json`:
/// hit `Summoner_SiphonVessel` (Ally) is Mana `-0.15 * GetStat(GetTarget(),
/// MaxMana)` and `Summoner_SiphonVessel_Mana` gives the instigator
/// `-GetStatModEffectiveValue(GetHitEvent(), Mana)`, i.e. what was drained;
/// `Summoner_ExtractVessel` is Health `-0.2 * MaxHealth` and
/// `Summoner_ExtractVessel_Heal` heals the owner by what was drained.
enum class Vessel { None, Siphon, Extract };
struct VesselDrain {
    Vessel kind = Vessel::None;
    float amount = 0;
};

inline constexpr uint64_t kSiphonVessel = 0x5429e82f11694fe8ULL;
inline constexpr uint64_t kExtractVessel = 0x5429e82b45d50deaULL;

/// Drains the pet for a Vessel ability; None for any other ability. The
/// pet gives only what it has, and Extract leaves it standing at 1 health:
/// this server has no pet death.
inline VesselDrain drain_pet(PetPools& pet, uint64_t ability_id) {
    VesselDrain out;
    const auto& vessel = pet_automation_detail::pet_rules().vessel;
    if (vessel.siphon_ability_id && ability_id == vessel.siphon_ability_id) {
        out.kind = Vessel::Siphon;
        out.amount = std::clamp(vessel.siphon_mana_ratio * pet.max_mana, 0.0f, pet.mana);
        pet.mana -= out.amount;
    } else if (vessel.extract_ability_id && ability_id == vessel.extract_ability_id) {
        out.kind = Vessel::Extract;
        out.amount = std::clamp(vessel.extract_health_ratio * pet.max_health, 0.0f, std::max(0.0f, pet.health - 1.0f));
        pet.health -= out.amount;
        // The owner's own drain is not a blow on the pet.
        if (pet.health_seen >= 0) pet.health_seen = std::min(pet.health_seen, pet.health);
    }
    return out;
}

/// `Summoner_Amplify` (hit targets 4, Ally: the pet) puts its 10 s buff on
/// the pet, not the owner: `Summoner_EssenceGen_Pet_1` counts it with
/// `GetEffectCount(GetInstigator(), Summoner_Amplify)`, the instigator being
/// the pet. Its `Summoner_Amplify_Damage` is DamageMult 1.25.
inline constexpr uint64_t kAmplify = 0x5429e8597cb56522ULL;
inline constexpr float kAmplifyDamageMult = 1.25f;

/// Owner abilities aimed at the pet, not the caster: `Summoner_Reconstruct`
/// (targeting `Default_TargetPet`, its hits Ally-only, design/ability-aim.json)
/// and `Summoner_Transpose` (`Default_TargetPet_Extended` and a `BehindTarget`
/// teleport, design/ability-hits.json). Summoner pass round 15: Reconstruct's
/// heal-over-time went on the Summoner and Transpose did nothing.
inline constexpr uint64_t kReconstruct = 0x5429e82f52892263ULL;
inline constexpr uint64_t kTranspose = 0x5429e83ef96f0000ULL;
inline bool aimed_at_pet(uint64_t ability_id) {
    return pet_automation_detail::pet_rules().vessel.aimed_at_pet_ability_ids.count(ability_id) != 0;
}

/// How many more of a ticking effect's ticks are due `elapsed` seconds after
/// it went on on the pet, `fired` having been dealt already. One every
/// `period` seconds from the moment it went on (one period in with
/// `IgnoreInitialTick`), none at or after `duration`; 0 means endless.
/// `Summoner_Reconstruct` (10 s, `TickTimer` 2.0, initial tick on,
/// design/effect-records.json) ticks at 0, 2, 4, 6 and 8 s.
inline int pet_ticks_due(double elapsed, double period, bool ignore_initial, double duration, int fired) {
    if (!(period > 0) || elapsed < 0) return 0;
    const double first = ignore_initial ? period : 0.0;
    if (elapsed < first) return 0;
    int reached = static_cast<int>((elapsed - first) / period) + 1;
    if (duration > 0) {
        const double span = duration - first;
        const int fits = span > 0 ? static_cast<int>(std::ceil(span / period)) : 0;
        reached = std::min(reached, fits);
    }
    return std::max(0, reached - fired);
}

/// A heal on the pet: health up by `amount`, never past its maximum. Returns
/// what was restored, which is what the number over the pet shows.
inline float heal_pet_pools(PetPools& pools, double amount) {
    if (!(amount > 0) || !(pools.health > 0)) return 0.0f;
    const float before = pools.health;
    pools.health = std::min(pools.max_health, pools.health + static_cast<float>(amount));
    return pools.health - before;
}

/// A blow the pet took since the last regeneration step: a fall in Health
/// since then stamps its own InCombatTimer (`PetPools::struck`). Extract
/// Vessel's drain lowers `health_seen` with it (`drain_pet`), so the owner's
/// own drain is no blow. Call once a step, before `pet_in_combat`.
inline void note_pet_blows(PetPools& pet, std::chrono::steady_clock::time_point now) {
    if (pet.health_seen >= 0 && pet.health < pet.health_seen) pet.struck.stamp(now);
    pet.health_seen = pet.health;
}

/// The pet's own IsInCombat, as this server tracks it: a blow on the pet
/// within InCombatTimer, or its owner in combat (the pet fights beside its
/// owner; #795 kept the same two signals).
inline bool pet_in_combat(const PetPools& pet, bool owner_in_combat, std::chrono::steady_clock::time_point now) {
    return owner_in_combat || pet.struck.active(now);
}

/// One regeneration step for a summoned pet at `rate`, the pet's own
/// evaluated HealthRegeneration (design/stat-definitions.json, Health's
/// `regen_rate` is HealthRegeneration): SummonerPet_Base inherits its creature
/// owner's HealthRegenerationRating (design/stat-initializers.json) and its
/// CharacterType 1.0 earns the x5 OutOfCombatBonus only while the pet is out of
/// combat, so a pet in combat still regenerates at the x1 rate. The rate is
/// the evaluator's; nothing here scales or suppresses it. Health never passes
/// MaxHealth; a dead pet (Health 0) stays dead. Returns the health restored.
inline float regenerate_pet_pools(PetPools& pet, double seconds, double rate) {
    const float before = pet.health;
    if (pet.health > 0 && seconds > 0 && std::isfinite(seconds) && rate > 0 && std::isfinite(rate)
        && pet.max_health > 0)
        pet.health = std::min(pet.max_health, pet.health + static_cast<float>(rate * seconds));
    pet.health_seen = pet.health;
    return pet.health - before;
}

/// Whether `ability` is in the kit of the pet whose summon effect is `pet`
/// (`Summoner_Pet_Mystic_Heal` of `Summoner_Pet_Mystic`) or in the General
/// kit every pet shares (`Summoner_Pet_General_Sit`, and
/// `Summoner_Pet_STTeleport`, named outside it: round 41's teleport was
/// refused as "not in Spirit Guardian's kit"). The pet performs these: their
/// costs and gates read `GetOwner()` as the pet
/// (`Summoner_Pet_Mystic_EssenceEruption`'s activation requirement).
inline constexpr std::string_view kPetTeleport = "Summoner_Pet_STTeleport";
inline bool pet_owns_ability(std::string_view pet, std::string_view ability) {
    const auto in = [&](std::string_view kit) {
        return ability.size() > kit.size() + 1 && ability.substr(0, kit.size()) == kit && ability[kit.size()] == '_';
    };
    const auto& teleport = pet_automation_detail::pet_rules().teleport_ability;
    return !pet.empty() && (in(pet) || in("Summoner_Pet_General") || (!teleport.empty() && ability == teleport));
}

/// A pet's summon effect and the effects named under it
/// (`Summoner_Pet_Hunter_SummonerStanceRef_Melee`): what `!reset` leaves on,
/// since taking the summon effect off sends the pet away.
inline bool pet_effect(std::string_view pet, std::string_view effect) {
    return !pet.empty() && effect.substr(0, pet.size()) == pet
        && (effect.size() == pet.size() || effect[pet.size()] == '_');
}

/// A pet swing's damage, Amplify's DamageMult on it while it stands.
inline int32_t pet_swing_damage(int32_t base, bool amplified) {
    return amplified ? static_cast<int32_t>(base * kAmplifyDamageMult + 0.5f) : base;
}

/// A pet kit hit's damage (`Summoner_Pet_Guardian_Stomp_Damage` is DamageMod
/// x 1.25): the swing's base scaled by the kit hit's coefficient over the
/// basic attack's, so the two keep the data's ratio. With no basic-attack
/// coefficient read the kit coefficient scales the base directly.
inline int32_t pet_kit_damage(int32_t swing_base, double kit_coefficient, double attack_coefficient,
                              bool amplified) {
    if (kit_coefficient <= 0) return 0;
    const double ratio = attack_coefficient > 0 ? kit_coefficient / attack_coefficient : kit_coefficient;
    return pet_swing_damage(static_cast<int32_t>(swing_base * ratio + 0.5), amplified);
}

/// A pet blow priced off its own sheet (`GameServer::pet_blow_on_npc`) as the
/// whole number the creature loses: rounded, and never under 1, as a player's
/// blow is (`DamageMath`, abilities/damage_math.h). Amplify is not added here:
/// its DamageMult already stands on the pet's sheet while it lasts.
inline int32_t pet_priced_damage(double blow) {
    return std::max<int32_t>(1, static_cast<int32_t>(std::lround(blow)));
}

/// A local tuning, not the data: Keith decided 2026-10-05 (Summoner pass
/// round 34) that a pet hit gives three times the record's Essence, since
/// the data's 1 per hit left the kit's prices (Brace 40) out of reach.
inline constexpr float kPetEssenceGainScale = 3.0f;

/// Summoner_Essence the owner gains per pet hit, `Summoner_EssenceGen_Pet_1`:
/// `(1 + inspiration) * (1 + amplify)`, inspiration being the owner's
/// Summoner_Passive_Inspiration bought and amplify Amplify on the pet, times
/// kPetEssenceGainScale.
///
/// Only the pet's basic attack builds it. No exported hit fires
/// `Summoner_EssenceGen_Pet_1` (design/effect-records.json: nothing recurses
/// into hit 0x5429e8c165838944), so which blows pay is this server's choice;
/// a kit hit paying it gave Stomp 18 of its 30 back off three goblins
/// (Keith, Summoner full test 4: "the stomp is building resources when it
/// shouldnt"). Kit abilities spend Essence; swings make it.
inline float essence_per_pet_hit(bool basic_attack, bool inspiration, bool amplified) {
    if (!basic_attack) return 0.0f;
    return static_cast<float>((1 + (inspiration ? 1 : 0)) * (1 + (amplified ? 1 : 0))) * kPetEssenceGainScale;
}

/// `Summoner_Amplify`'s speed on the pet: `Summoner_Amplify_AttackSpeed`
/// PhysicalSpeed 0.25 and `_CastSpeed` MagicalSpeed 0.25
/// (design/effect-records.json:106955, 106717). The pet swings, and the
/// Mystic heals, that much more often while it stands: the interval over
/// (1 + 0.25). Full test 3: Amplify on the Hunter raised its blow 12 -> 15
/// and left its swing at 1.95 s.
inline constexpr double kAmplifySpeed = 0.25;
inline std::chrono::milliseconds pet_swing_interval(std::chrono::milliseconds base, bool amplified) {
    if (!amplified) return base;
    return std::chrono::milliseconds(static_cast<long long>(std::lround(base.count() / (1.0 + kAmplifySpeed))));
}

/// The summoned vessel's MoveSpeedMult before an effect moves it. The pet
/// open sends 1.0 (`mount_stats`). A vessel is not an ordinary NPC, so it
/// does not take `NPC_Elite_Scalar`'s 1.05. Hunter's unconditional 1.1
/// initializer (`StatInitializerList` `SummonerPet_Hunter`) is not read
/// here: the open's base stays 1.0 until a vessel sheet resolves it.
inline constexpr float kPetMoveSpeedMultBase = 1.0f;

/// The pet's run-speed scale from the shared MoveSpeedMult reader
/// (`move_speed_mult_delta` / `move_speed_mult_scale`) and, beside it, the
/// snare share (`combined_run_speed_scale`). `crowd_control_scale` is 1
/// when nothing snares the pet. An effect with no real end is left out of
/// the sum, the same rule an NPC's chase uses. Inspiration's record grants
/// no MoveSpeedMult, so it does not change this; Amplify's
/// `Summoner_Amplify_MoveSpeed` is 0.25 on that stat while the effect stands.
/// It multiplies the vessel's own run speed (`pet_brain_config`'s 700). The
/// open's MoveSpeedMult item stays 1.0: a pet is a simulated proxy, and the
/// pace is the movement update, not a second multiply on the client.
inline float pet_run_speed_scale(const std::vector<StatusEffect>& effects,
                                 std::chrono::steady_clock::time_point now,
                                 float crowd_control_scale = 1.0f,
                                 std::optional<float> low = std::nullopt,
                                 std::optional<float> high = std::nullopt) {
    const float move_speed_scale = move_speed_mult_scale(
        kPetMoveSpeedMultBase, move_speed_mult_delta(effects, now), low, high);
    return combined_run_speed_scale(crowd_control_scale, move_speed_scale);
}

/// The pet's pools as its StatsComponent carries them: the element ids and
/// records of the open's stat array (GameServer::mount_stats), so an update
/// replaces those four entries. Its open borrowed a mount's sheet (Mana 0 of
/// 1), so without this a Vessel moved nothing the client could draw.
inline std::vector<aoc::wire::StatArrayItem> pet_pool_stats(const PetPools& pet) {
    return {
        {17, 0x0000631f5cd65678ULL, pet.health},     // Health
        {3,  0x0000631f5d125679ULL, pet.max_health}, // MaxHealth
        {18, 0x0000634d48455678ULL, pet.mana},       // Mana
        {6,  0x0000634d486d5679ULL, pet.max_mana},   // MaxMana
        {20, kSummonerEssenceStat, pet.essence},     // Summoner_Essence, the owner's (an id the open does not use)
    };
}

}  // namespace aoc::world
