#pragma once
// What Corruption does to one player's damage on another (docs/pvp-corruption.md "Dampening"): the one place the
// server asks `corruption_rules::damage_multiplier` for a blow it priced itself. Every class meets the same rule; the
// caller decides whether the blow needs it at all (`native_damage`: the Cleric's and Tank's native DamageMod formula
// carries the term, `CalculateDamageDampening`, native_damage_context.cpp, so its amount is never multiplied again).
// The tier and the dampening come from the loaded stat design's two curves (`corruption_rules`), handed in by the caller.
#include "features/pvp/net/pvp_flags.h"

#include <string>

namespace aoc::stats { class StatDesignData; }

namespace aoc::pvp {

/// What `attacker_char_id`'s Corruption does to a blow it deals to `victim_char_id`: `corruption_rules::damage_multiplier`
/// of the attacker's `corruption_tier(PvpFlags::held(...).corruption)` and of whether the victim stands NonCombatant now
/// (green: `PvpFlags::state(...).tier`). 1 when the attacker holds no Corruption, when the victim is purple or red, when
/// the two are the same character (a character striking themself has no attacker) and when there is no attacking
/// character (an empty id: a creature, a zone nobody owns).
///
/// `design` supplies the two curves. When `design` is null (the server loaded none and warned once at load) this
/// returns 1, the blow undampened. When the blow needs a curve `design` lacks, the design data is broken, not the
/// blow: this logs an error naming the curve and returns 1 (what every class but the Cleric and the Tank dealt before
/// the rule existed), and the server goes on.
float corruption_dampening(const stats::StatDesignData* design, const PvpFlags& flags,
                           const std::string& attacker_char_id, const std::string& victim_char_id);

}  // namespace aoc::pvp
