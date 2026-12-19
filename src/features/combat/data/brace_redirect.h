#pragma once

// The Guardian's Brace sends part of every blow it takes back at whoever
// struck it (#1610).
//
// `Summoner_Pet_Guardian_Brace` (design/effect-reactions.json) carries one
// reaction, `Summoner_Pet_Guardian_Guard_v4_Reflect_Trigger`: on OwnerIsHit,
// when the blow's Health stat mod on the pet is below zero and its source is
// not itself a reaction, it lands `Summoner_Pet_Guardian_Brace_Redirect` on
// the HitSource. That hit's Health magnitude, also named
// `Summoner_Pet_Guardian_Brace` (design/effect-records.json, magnitudes), is
//
//     const DmgMod = -EvalFormula(<DamageMod>);
//     const max = GetTerm(<max term>);            // the record's term "2.5"
//     const reflectDmg = 0.5 * Abs(GetStatModValue(GetHitEvent(), GetOwner(), <Health>));
//     -Min(reflectDmg, max * DmgMod)
//
// so half the blow the pet was dealt, at most what a 2.5-coefficient hit of
// the pet's own (`DamageMod` with the record's 2.5) would deal the striker.
// The pet's kit effects are not in the effect engine here (`ActivePet::
// kit_effects`), so its OwnerIsHit never sees this reaction: the landing of a
// blow on the pet (`land_blow_on_pet` for creatures, `commit_pet_hit` for
// players) asks these instead.

#include <cstdint>

namespace aoc::combat {

/// `Summoner_Pet_Guardian_Brace_Redirect` (design/ability-hits.json key 2,
/// design/effect-records.json hits).
inline constexpr uint64_t kBraceRedirectHit = 0x5429e8dbbfd90009ULL;
/// `Summoner_Pet_Guardian_Brace`, the kit ability whose effect carries the
/// reaction (design/ability-definitions.json).
inline constexpr uint64_t kBraceAbility = 0x5429e8dbb7360000ULL;
/// `Summoner_Pet_Guardian_Guard_v4_Reflect_Trigger`, the reaction on
/// `Summoner_Pet_Guardian_Brace` that fires `kBraceRedirectHit`
/// (design/effect-reactions.json).
inline constexpr uint64_t kBraceReflectReaction = 0x5429e8dbc15e000bULL;
/// The share of the blow `reflectDmg` reads: `0.5 * Abs(GetStatModValue(...))`
/// in the `Summoner_Pet_Guardian_Brace` magnitude's value.
inline constexpr double kBraceRedirectShare = 0.5;

/// Whether a blow that asked `requested` Health of a braced pet answers with
/// the redirect: Brace stands, the blow asked Health (the trigger's
/// `GetStatModValue(...) < 0`, the asked amount as every OwnerIsHit event here
/// carries it, before Brace's TempHealth takes it), and the blow's source is
/// not a reaction (`GetRecordTypeId(GetHitSourceRecord(...)) !=
/// GetReactionTypeId()`), so two reflects never answer each other.
bool brace_redirects(bool brace_standing, double requested, uint64_t source_type);

/// What the redirect deals: `kBraceRedirectShare` of the blow asked of the pet,
/// never more than `cap`, the pet's own blow at the record's `max` coefficient
/// on the striker. Nothing for a blow or cap of nothing.
double brace_redirect_damage(double requested, double cap);

}  // namespace aoc::combat
