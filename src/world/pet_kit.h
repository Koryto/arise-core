#pragma once
#include "world/pet_automation.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// A pet kit ability's data, read for the pet that performs it
/// (`GameServer::handle_pet_ability_use`). The pet is not a combatant of
/// this server's effect world, so these say which of the ability's hits a
/// press fires and at whom, and the server lands them from the pet.

/// The leading number of a record's expression: `30`, `-30 + GetEffectCount(...)`
/// -> -30, `1.75 * (1 + 0.25 * ...)` -> 1.75. Nothing when it does not start
/// with one.
inline std::optional<double> leading_number(std::string_view expression) {
    const std::string text(expression);
    const char* start = text.c_str();
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
    char* end = nullptr;
    const double value = std::strtod(start, &end);
    if (end == start) return std::nullopt;
    return value;
}

/// What an `_OwnerCost` hit's Summoner_Essence magnitude takes from the owner:
/// `Summoner_EssenceCost_30` is `-30`, `Summoner_Pet_Mystic_EssenceEruption_EssenceCost`
/// `-30 + GetEffectCount(GetSource(), <Compassion>)` (the count is the
/// Mystic's Compassion stacks, which this server does not keep on the pet,
/// so the price is the constant). Zero for a magnitude that gives.
inline float owner_essence_cost(std::string_view value) {
    const auto number = leading_number(value);
    return number && *number < 0 ? static_cast<float>(-*number) : 0.0f;
}

/// The Essence an ability's activation requirement asks the owner to hold:
/// `GetStat(GetOwner(), <Essence>) >= 30.0 || GetStat(GetCreatureOwner(GetOwner()), <Essence>) >= 30.0`
/// -> 30. Guard_Toggle asks `>= 0.0` while its OwnerCost hit takes 40, so
/// the gate and the price are two numbers. Nothing when it names no `>=`.
inline std::optional<float> essence_threshold(std::string_view requirement) {
    const auto stat = requirement.find("GetStat(");
    if (stat == std::string_view::npos) return std::nullopt;
    const auto at = requirement.find(">=", stat);
    if (at == std::string_view::npos) return std::nullopt;
    const auto number = leading_number(requirement.substr(at + 2));
    return number ? std::optional<float>(static_cast<float>(*number)) : std::nullopt;
}

inline bool is_owner_cost_hit(std::string_view name) {
    constexpr std::string_view kTail = "_OwnerCost";
    return name.size() >= kTail.size() && name.substr(name.size() - kTail.size()) == kTail;
}

/// A hit that answers a blow the pet takes rather than its press:
/// `Summoner_Pet_Guardian_Brace_Redirect` reflects half of the hit event's
/// Health change (`GetStatModValue(GetHitEvent(), ...)`), and its key is in
/// no notify of Brace's montage. Landed at the press it struck the Guardian's
/// target for 60 every time Brace went on (Summoner pass round 32).
inline bool is_reactive_hit(std::string_view name) {
    constexpr std::string_view kTail = "_Redirect";
    return name.size() >= kTail.size() && name.substr(name.size() - kTail.size()) == kTail;
}

/// One hit of a kit ability: its own key, or a projectile's landing.
struct KitHit {
    int key = 0;
    std::string name;
    uint64_t id = 0;
    bool projectile = false;
};

/// Whether a kit ability names a ranged-stance hit: `Ranged` in the name,
/// the price aside (`RangedEviscerate`, `RangedIncap_Hit`, `Lunge_Ranged`).
inline bool kit_has_ranged_hits(const std::vector<KitHit>& hits) {
    for (const auto& hit : hits)
        if (hit.name.find("Ranged") != std::string::npos && !is_owner_cost_hit(hit.name)) return true;
    return false;
}

/// Which of a kit ability's hits a press fires from the pet, in the record's order.
/// - The `_OwnerCost` hit is the owner's price, charged before anything lands.
/// - A hit another of its hits reaches by recursion lands through that one:
///   `Summoner_Pet_Hunter_Eviscerate_AOE` (key 4) through `_Eviscerate`'s
///   `_Recursive`, `Summoner_Pet_Mystic_Recreate_Amplified` (key 3) through `_Recreate`.
/// - `_CriticalTrigger` fires on a critical hit, which a pet's blow never rolls here.
/// - The Hunter's kit names its ranged-stance hits `Ranged` (`RangedEviscerate`,
///   `RangedIncap_Hit`, `Lunge_Ranged`): in ranged stance only those fire, in
///   melee stance all the others.
/// - A hit named twice (`RangedEviscerate`: own key 3 and its projectile's
///   landing) fires once, as the projectile's landing: the ranged montage
///   `ABLT_SpiritHunter_Eviscerate_Ranged` fires projectile key 1 and names
///   no hit key 3 (design/ability-gates.json), and key 3's number pairs it
///   with `Summoner_Pet_Hunter_Eviscerate_AOE`, a sphere round the pet that
///   held no goblin from range (Summoner full test 4, 10:58:16: "reaches 0 mob(s)").
inline std::vector<KitHit> kit_hits_to_fire(const std::vector<KitHit>& hits,
                                            const std::set<uint64_t>& reached_by_recursion, bool ranged) {
    const bool has_ranged = kit_has_ranged_hits(hits);
    std::set<uint64_t> thrown;
    for (const auto& hit : hits)
        if (hit.projectile) thrown.insert(hit.id);
    std::vector<KitHit> out;
    std::set<uint64_t> seen;
    for (const auto& hit : hits) {
        if (!hit.id || is_owner_cost_hit(hit.name) || reached_by_recursion.count(hit.id)) continue;
        if (hit.name.find("_CriticalTrigger") != std::string::npos) continue;
        if (is_reactive_hit(hit.name)) continue;
        if (has_ranged && (hit.name.find("Ranged") != std::string::npos) != ranged) continue;
        if (!hit.projectile && thrown.count(hit.id)) continue;
        if (!seen.insert(hit.id).second) continue;
        out.push_back(hit);
    }
    return out;
}

/// Which montage step of a kit ability the pet plays: the Hunter's kit
/// carries its ranged-stance montage second -- `ABLT_SpiritHunter_Disengage`
/// after `_Engage` (Lunge), `_Incap_Range` after `_Incap_Melee`,
/// `_Eviscerate_Ranged` after `_Eviscerate_Melee` (design/ability-gates.json
/// `steps`) -- so a ranged pet plays step 1 of an ability that has ranged
/// hits and two steps. Everything else plays step 0 (the Guardian's and the
/// Hunter's basic attacks alternate their two steps as swings, and have no
/// ranged hit). Full test 4: the ranged Hunter played `_Engage` for Lunge
/// and timed its hits off it.
inline int kit_stance_step(bool ranged, bool has_ranged_hits, size_t steps) {
    return ranged && has_ranged_hits && steps > 1 ? 1 : 0;
}

/// A pet's basic attack lands the one hit its montage strikes with, pressed
/// or swung: `Summoner_Pet_Guardian_Attack` carries key 1 `_Hit_Cleave` and
/// key 99 `_Hit_Single`, and `ABLT_SpiritGuardian_Attack01` notifies only key
/// 99 (and 2, its FX). Keith 2026-10-06, round 41: "the auto attack is not
/// meant to be a cleave and isn't" (a `!cast` of it struck 3 goblins through
/// the cleave). An attack with no hit on `key` keeps what it fires.
inline std::vector<KitHit> basic_attack_hits(const std::vector<KitHit>& fire, int key) {
    std::vector<KitHit> out;
    for (const auto& hit : fire)
        if (!hit.projectile && hit.key == key) out.push_back(hit);
    return out.empty() ? fire : out;
}

/// Whom a pet's hit lands on. The targeting record says it where it names
/// the pet or its owner (`Default_Self` is the pet, the caster;
/// `Default_TargetPet*` the pet; `Default_TargetPetOwner` the owner); else the
/// hit's `applicable_targets` mask does: Enemy (2) the mob(s), Ally (4) or
/// the group bit (8) the owner, Self (1) alone the pet.
///
/// A mask of Enemy alone wins over the record: the record is the one whose
/// targeting key has the hit key's number, which the montage's notify does
/// not promise (its own TargetingKey is not exported, abilities/targeting_catalog.h).
/// `Summoner_Pet_Hunter_RangedIncap_Hit` (hit key 2, ApplicableTargets 2)
/// shares its number with `Default_TargetPetOwner` (targeting key 2) and put
/// the ranged Incapacitate on the Summoner (full test 4, 10:57:53). It is the
/// only pet kit hit with that clash in design/ability-hits.json.
enum class KitAim { Enemy, Owner, Pet };
inline KitAim kit_hit_aim(std::string_view targeting, uint8_t targets) {
    if (targets == 2) return KitAim::Enemy;
    if (targeting == "Default_Self") return KitAim::Pet;
    if (targeting == "Default_TargetPetOwner") return KitAim::Owner;
    if (targeting.substr(0, 17) == "Default_TargetPet") return KitAim::Pet;
    if (targets & 2) return KitAim::Enemy;
    if (targets & (4 | 8)) return KitAim::Owner;
    return KitAim::Pet;
}

/// Whether a friendly hit goes to the friendly player its owner has
/// selected rather than to the owner. Retail aims Mystic Cleanse's
/// `_Cleanse_Hit` and Recreate's heal through `General_SingleTarget`
/// (mask 5, Self | Friendly: the pet's one picked target), and every
/// `_OwnerCost` through `Default_TargetPetOwner` (mask 4), so the cleanse
/// reaches the picked ally while the Essence is still paid by the owner,
/// once. A hit with no targeting (Incapacitate's cost) stays on the owner.
inline bool kit_hit_takes_selected_friend(std::string_view targeting, uint8_t targets) {
    return kit_hit_aim(targeting, targets) == KitAim::Owner && targeting == "General_SingleTarget" &&
           (targets & 4) != 0;
}

/// A requirement a pet's hit asks of the pet itself,
/// `GetEffectCount(GetInstigator(), $#<type>:<effect id>$) > 0`
/// (`Summoner_Pet_Mystic_Recreate_Amplified`: Amplify on the pet). The pet is
/// not in the effect world, so it is answered from what the pet carries.
/// Nothing for any other shape, which the effect engine answers as usual.
inline std::optional<bool> pet_instigator_requirement(std::string_view requirement,
                                                      const std::vector<uint64_t>& carried) {
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\r' || text.front() == '\n')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\r' || text.back() == '\n' || text.back() == ';'))
            text.remove_suffix(1);
        return text;
    };
    requirement = trim(requirement);
    constexpr std::string_view kHead = "GetEffectCount(GetInstigator(), $#";
    if (requirement.substr(0, kHead.size()) != kHead) return std::nullopt;
    const auto colon = requirement.find(':', kHead.size());
    const auto close = requirement.find("$)", kHead.size());
    if (colon == std::string_view::npos || close == std::string_view::npos || colon > close) return std::nullopt;
    const auto digits = requirement.substr(colon + 1, close - colon - 1);
    uint64_t id = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') return std::nullopt;
        id = id * 10 + static_cast<uint64_t>(c - '0');
    }
    bool has = false;
    for (const auto one : carried) has = has || one == id;
    const auto test = trim(requirement.substr(close + 2));
    if (test == "> 0" || test == ">= 1" || test == ">0" || test == ">=1") return has;
    if (test == "== 0" || test == "==0" || test == "< 1") return !has;
    return std::nullopt;
}

/// A kit hit whose targeting lets it land from 50 m (`Default_Melee_LockedTargetRange`,
/// valid_distance 5000) is a leap: the Hunter's melee Lunge. The pet closes to
/// its target before it lands, this far short of it.
inline bool kit_hit_leaps(std::string_view targeting) { return targeting == "Default_Melee_LockedTargetRange"; }
inline constexpr double kPetLeapShortCm = 150.0;

/// The ranged Hunter's Lunge plays `ABLT_SpiritHunter_Disengage` (step 1, design/ability-gates.json:144485), a jump
/// backwards that is root motion in the animation: the step has no lunge notify (`"lunges": []`, where the melee
/// step's Engage has one that closes on the mob), so nothing exported moves the pet and the server must. Its one
/// enemy hit, `Summoner_Pet_Hunter_Lunge_Ranged`, is the landing that carries it.
inline bool kit_hit_disengages(std::string_view hit_name) {
    return pet_automation_detail::pet_rules().disengage_hits.count(std::string(hit_name)) != 0;
}
/// How far it jumps: the root motion's distance is not exported, so the reach of the hit it lands on the way
/// (`Default_Melee_600`, the ability's targeting key 3): the pet ends out of the 6 m it just struck in. A server
/// choice, like `kPetLeapShortCm`.
inline constexpr double kPetDisengageCm = 600.0;

/// Where a disengage lands: `distance` straight away from the mob, from where the pet stands; a pet standing on the
/// mob goes back along the way it faces (yaw in degrees, the movement update's).
inline std::array<double, 2> disengage_point(double pet_x, double pet_y, double mob_x, double mob_y,
                                             double facing_deg, double distance) {
    double dx = pet_x - mob_x, dy = pet_y - mob_y;
    double gap = std::sqrt(dx * dx + dy * dy);
    if (gap < 1.0) {
        const double yaw = facing_deg * 3.14159265358979323846 / 180.0;
        dx = -std::cos(yaw);
        dy = -std::sin(yaw);
        gap = 1.0;
    }
    return {pet_x + dx / gap * distance, pet_y + dy / gap * distance};
}

/// How long a kit projectile flies to a mob `distance_cm` away at the projectile's own speed
/// (design/projectile-speeds.json: Eviscerate's is 3500 cm/s): nothing for an unknown speed.
inline double kit_flight_seconds(double distance_cm, double speed_cm_s) {
    return speed_cm_s > 0 && distance_cm > 0 ? distance_cm / speed_cm_s : 0.0;
}

/// A pet's hidden class marker, from its Pet.Summon effect's name:
/// `Summoner_Pet_Hunter` -> `Summoner_Pet_Hunter_IsHunter`. Empty for a
/// name that is not a `Summoner_Pet_` one.
inline std::string pet_marker_name(std::string_view summon) {
    constexpr std::string_view kHead = "Summoner_Pet_";
    if (summon.size() <= kHead.size() || summon.substr(0, kHead.size()) != kHead) return {};
    const auto kind = summon.substr(kHead.size());
    if (kind.find('_') != std::string_view::npos) return {};
    return std::string(summon) + "_Is" + std::string(kind);
}

/// A notify of the kit ability's montage: when (montage seconds, which are
/// wall seconds for a pet, whose montages play at rate one) and which key.
struct KitMoment {
    double at = 0;
    int key = 0;
};

/// When one of a kit ability's hits lands, in seconds after the press: the
/// montage's own `AoCAbilityHit` for its key, or for a projectile's landing
/// the `AoCFireProjectile` that looses it. A key the montage does not name
/// lands with the montage's first such moment; a montage with none, at the
/// press. Round 24: Recreate healed the Summoner before its cast was done,
/// because every hit landed at the press.
inline double kit_hit_seconds(const std::vector<KitMoment>& hits, const std::vector<KitMoment>& fires, int key,
                              bool projectile) {
    const auto& first = projectile ? fires : hits;
    const auto& second = projectile ? hits : fires;
    for (const auto& list : {&first, &second})
        for (const auto& one : *list)
            if (one.key == key) return one.at > 0 ? one.at : 0.0;
    if (!first.empty()) return first.front().at > 0 ? first.front().at : 0.0;
    if (!second.empty()) return second.front().at > 0 ? second.front().at : 0.0;
    return 0.0;
}

/// The yaw (degrees, the movement update's) from one point to another.
inline double yaw_toward(double from_x, double from_y, double to_x, double to_y) {
    return std::atan2(to_y - from_y, to_x - from_x) * 180.0 / 3.14159265358979323846;
}

/// Whether a pet facing `facing` has to turn to face `wanted`: more than
/// `tolerance` degrees off, either way round.
inline bool needs_turn(double facing, double wanted, double tolerance = 10.0) {
    double off = std::fmod(wanted - facing, 360.0);
    if (off > 180.0) off -= 360.0;
    if (off < -180.0) off += 360.0;
    return std::abs(off) > tolerance;
}

/// The pet's Sit (`Summoner_Pet_General_Sit`) puts `General_Rest` on it,
/// endless. Sitting, it stays where it sat and does not swing until its
/// owner gives it another order, presses a kit ability or goes
/// `kPetRestBreakCm` off (Keith, round 41: "he sat but then followed").
/// The record names nothing that ends it; a player's rest ends on a step.
inline bool is_rest_effect(std::string_view effect_name) {
    return pet_automation_detail::pet_rules().rest_effects.count(std::string(effect_name)) != 0;
}
inline constexpr double kPetRestBreakCm = 3000.0;

/// A local tuning, not the data: Keith decided 2026-10-06 (Summoner pass
/// round 46: "if pet gets X distance away we need this skill auto cast")
/// that a pet farther than this from its owner casts `Summoner_Pet_STTeleport`
/// on its own. The data lists STTeleport in ST_SummonerPet_General, the
/// state tree every pet runs, but names no distance for it. Past
/// `kPetRestBreakCm`, so a sitting pet stands and follows first.
inline constexpr double kPetLeashTeleportCm = 4000.0;

/// Whether a pet at `pet` has strayed far enough from its owner at `owner`
/// to teleport back: farther than `kPetLeashTeleportCm`, height counted (an
/// owner up a cliff is as far off as one across a field).
inline bool pet_leash_teleport_due(const std::array<double, 3>& owner, const std::array<double, 3>& pet) {
    const double dx = owner[0] - pet[0], dy = owner[1] - pet[1], dz = owner[2] - pet[2];
    return dx * dx + dy * dy + dz * dz > kPetLeashTeleportCm * kPetLeashTeleportCm;
}

/// The Guardian's Guard buff (`Summoner_Pet_Guardian_Guard_Effect_v2`, the
/// v3 the data also carries) and its Brace: while either stands the pet
/// holds its ground and does not swing (Keith, round 24: "pet can still move
/// when in guard, should be still"; round 32: "pet still attacks while
/// braced").
inline bool holds_ground(std::string_view effect_name) {
    return effect_name.find("_Guard_Effect") != std::string_view::npos ||
           pet_automation_detail::pet_rules().holds_ground_effects.count(std::string(effect_name)) != 0 ||
           is_rest_effect(effect_name);
}

/// A kit ability that a second press takes back off: its name ends in
/// `_Toggle` (`Summoner_Pet_Guardian_Guard_Toggle`), or it is listed in
/// `design/pet-rules.json` (`kit_rules.toggle_abilities`).
inline bool is_toggle_ability(std::string_view ability_name) {
    constexpr std::string_view suffix = "_Toggle";
    if (pet_automation_detail::pet_rules().toggle_abilities.count(std::string(ability_name)) != 0) return true;
    return ability_name.size() > suffix.size() &&
           ability_name.substr(ability_name.size() - suffix.size()) == suffix;
}

/// Whether a kit ability's pose stays up for as long as its effect stands:
/// a `_Toggle`'s montage has a Loop section, or it is listed in
/// `design/pet-rules.json` (`kit_rules.pose_hold_abilities`).
inline bool kit_pose_holds(std::string_view ability_name) {
    constexpr std::string_view suffix = "_Toggle";
    if (pet_automation_detail::pet_rules().pose_hold_abilities.count(std::string(ability_name)) != 0) return true;
    return ability_name.size() > suffix.size() &&
           ability_name.substr(ability_name.size() - suffix.size()) == suffix;
}

/// How close a pet has to be to the mob a kit ability is aimed at before it
/// performs it: a leap (`kit_hit_leaps`) closes the gap itself, a ranged pet
/// strikes from `ranged_cm`, a melee one from its heel distance plus the
/// mob's body. Out of it, the pet runs to the mob first (Keith, round 32:
/// "it doesn't run over and cast on my target").
inline double kit_reach_cm(bool leaps, bool ranged, double ranged_cm, double heel_cm, double body_radius_cm) {
    if (leaps) return 5000.0;   // Default_Melee_LockedTargetRange's valid distance
    return ranged ? ranged_cm : heel_cm + body_radius_cm;
}

/// Whether a friend's health leaves anything for a heal to do (Keith, round
/// 32: "pet still heals if targeted player is already full hp").
inline bool needs_healing(double current, double maximum) { return maximum > 0 && current < maximum; }

/// A hit's requirement for a [Pet] line, so a refusal says what it asked:
/// `(GetSkillPurchased(GetCreatureOwner(GetInstigator()), ...Ward))`. Runs
/// of whitespace become one space and it stops at 220 characters.
inline std::string requirement_text(std::string_view requirement) {
    std::string out = "(";
    bool space = false;
    for (const char c : requirement) {
        const bool blank = c == ' ' || c == '\t' || c == '\r' || c == '\n';
        if (blank) { space = out.size() > 1; continue; }
        if (space) out += ' ';
        space = false;
        out += c;
        if (out.size() >= 220) { out += "..."; break; }
    }
    return out + ")";
}

/// Whether `hit` is one of the ability's own keyed hits (`HitsIds`), the
/// only ones an FX of the ability can hang off (Essence Eruption's _Apply,
/// key 1, under its _Explosion). A hit reached only by recursion
/// (`_Weaken`, `_ShieldAllies_Check`) names no key; confirmed bare on the
/// goblins in round 34 it drew something "like a heal animation" (Keith).
inline bool kit_hit_is_keyed(const std::map<int, uint64_t>& keyed_hits, uint64_t hit) {
    for (const auto& [key, id] : keyed_hits)
        if (id == hit) return true;
    return false;
}

/// Whether a standing effect named `effect_name` on its target pauses a pet's
/// autonomous attacks. Retail's pet StateTree (ST_SummonerPet_General,
/// state `AutoValidator`) re-enters `Auto` only while its PrimaryTarget has
/// neither `Summoner_Pet_Hunter_Incap` nor `Summoner_Pet_Hunter_Incap_Ranged`
/// (STC_HasEffect, Invert); otherwise it goes to `Movement Mode` and does
/// not swing. Both records carry `Debuff.Incapacitated`
/// (design/effect-records.json). The tree names the two effects, so this
/// does too, rather than every Incapacitated effect.
inline bool pauses_pet_auto_attack(std::string_view effect_name) {
    return pet_automation_detail::pet_rules().auto_attack_pause_effects.count(std::string(effect_name)) != 0;
}

}  // namespace aoc::world
