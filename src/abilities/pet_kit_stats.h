#pragma once

#include "abilities/effect_record_catalog.h"
#include "abilities/npc_damage.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <vector>

namespace aoc::abilities {

/// The effect ids of a pet's kit that still stand at `now`
/// (`ClientState::ActivePet::kit_effects`): an entry whose end is set and has
/// passed is gone; an entry with no end (a default time point, or none kept)
/// is endless.
std::vector<uint64_t> standing_kit_effects(
    const std::map<uint64_t, uint32_t>& kit_effects,
    const std::map<uint64_t, std::chrono::steady_clock::time_point>& kit_effect_until,
    std::chrono::steady_clock::time_point now);

/// What the standing effects `effects` add to a pet's evasion against a blow
/// of `school`: the sum of their stat mods whose magnitude moves `Evasion`, or
/// the school's own `PhysicalEvasion` / `MagicalEvasion`. Both school
/// evasions start from GetStat(GetOwner(), Evasion) (design/stat-definitions.json),
/// so a plain Evasion mod counts for either. Summoner_PhaseOut carries an
/// Evasion of 100 (design/effect-records.json:197078).
///
/// A value counts only when it is a plain number (`aoc::stats::literal_bound`):
/// an expression, or a number followed by comment lines
/// (`General_Dodge_MagicalEvasion`), takes a sheet to evaluate and is not read
/// here. None of the effects the data puts on a pet writes its evasion so.
double standing_evasion(const std::vector<uint64_t>& effects, const EffectRecordCatalog& records,
                        NpcSchool school);

}  // namespace aoc::abilities
