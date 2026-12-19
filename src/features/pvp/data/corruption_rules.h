#pragma once
// What a kill adds to the killer's Corruption and Blight, and what a death takes off (docs/pvp-corruption.md).
//
// All three are the client's own design data, the formulas of GameStatProfile 0x636A8AD25678 (CacheDB type
// 0x6A9C0102F8F941C0, read with design generator; the command and the rows are quoted in docs/pvp-corruption.md
// "Formulas"):
//   CorruptionAddedOnKill      1.0 for a kill of an owned creature; otherwise D = killer level - victim level, and
//                              the base is 1.0 + Max(0, D) * 0.2 when D >= 5 and 1.0 below that; then
//                              + Blight * 0.5, Blight being the killer's `Corruption_Blight` (GetStat on the instigator)
//   BlightAddedOnKill          1.0 + D * 0.1 when D >= 5, 1.0 below that; none for an owned creature
//   CorruptionReductionOnDeath toReduce = Max(2.0, Corruption * 0.5); when Corruption - toReduce < 1.0 the death takes
//                              all of it (toReduce = Corruption)
// A player's kill of a player takes the level and Blight terms; the kill of a player's mount takes the owned-creature
// branch, a flat `kOwnedCreatureKillCorruption` and no Blight (PvpFlags::killed_mount, #1306). A pet's kill of a creature
// gives no Corruption in this server.
//
// The tier and the damage it dampens are the client's design data too, not the GameStatProfile's, and they are read from
// the loaded design, never copied: the stat `Corruption_Tier` is Floor(EvalCurve(Corruption->CorruptionTier, Corruption))
// (design/stat-definitions.json:19493, the curve design/stat-curves.json:2755), and a Corrupted attacker's damage on a
// NonCombatant is multiplied by 1 - EvalCurve(CorruptionTier->Dampening, tier) (design/stat-curves.json:2817; the
// condition and the 1 - Damp are BurnFormula's term, design/stat-formulas.json:2768). One rule for every class: the
// native damage formula reads it through `damage_multiplier` (native_damage_context.cpp, `CalculateDamageDampening`),
// and every blow priced any other way applies it where it is priced (features/pvp/net/corruption_dampening.h),
// whoever strikes. A design that lacks a curve answers nothing (nullopt), and each caller decides what that costs it.
//
// A kill between the two sides of one event is the one exception to what a kill adds (`event_opponents`): the Attacker
// and the Defender of one instance are fighting the event's fight, and it charges neither. Which records those are is
// the design's (looked up by name); this header does not know the caravans that raise such an event.
//
// The entries a corrupted character's death drops to the ash pile (docs/player-death-ashes.md R5) are the client's design data as well, the formula
// CorruptedDeathNumItemsToDrop (docs/pvp-corruption.md:167-177): RandIntRange(Round(EvalCurve(CorruptionTier->MinItemDrop, tier)), Round(EvalCurve(
// CorruptionTier->MaxItemDrop, tier))), read here from the loaded design and never copied.
#include "features/pvp/data/pvp_rules.h"
#include "protocol/emit/alignment_codec.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::stats { class StatDesignData; }

namespace aoc::pvp::corruption_rules {

/// The two curves of the stat design the tier and the dampening are read from, by their record names
/// (design/stat-curves.json:2755 and :2817).
inline constexpr std::string_view kTierCurve = "Corruption->CorruptionTier";
inline constexpr std::string_view kDampeningCurve = "CorruptionTier->Dampening";
inline constexpr std::string_view kDropRateAdditiveCurve = "CorruptionTier->DropRateAdditive";
inline constexpr std::string_view kMoveSpeedReduxCurve = "CorruptionTier->MoveSpeedRedux";
/// The two curves of the entries a corrupted death drops (design/stat-curves.json:2979 and :2925).
inline constexpr std::string_view kMinItemDropCurve = "CorruptionTier->MinItemDrop";
inline constexpr std::string_view kMaxItemDropCurve = "CorruptionTier->MaxItemDrop";

/// The two alignment records of an event's sides, by their names in design/character-relationships.json (:189-190 and
/// :218-219: Event_Attacker 0x5429e458e5be0001, Event_Defender 0x5429e458e5c70002). The ids are asked of the loaded design
/// (`IPvpFlagSink::alignment_named`), never copied here; an event carries one of them with the event's instance guid.
inline constexpr std::string_view kEventAttackerAlignment = "Event_Attacker";
inline constexpr std::string_view kEventDefenderAlignment = "Event_Defender";

/// The Corruption a kill of an owned creature adds (a player's mount), loaded from design/pvp-rules.json.
inline float owned_creature_kill_corruption() { return pvp_rules().corruption.owned_creature_kill_corruption; }

/// The Corruption a kill of a player adds: `killer_blight` is the killer's Blight BEFORE this kill's own is added
/// (docs/pvp-corruption.md "Wire": Action/PvP pkt 1197's delta is 1.0, Go Corrupt pkt 275's 1.5 follows a Blight of 1).
float added_on_kill(uint32_t killer_level, uint32_t victim_level, float killer_blight);

/// The Blight a kill of a player adds.
float blight_on_kill(uint32_t killer_level, uint32_t victim_level);

/// The Corruption a death takes off a character holding `corruption`; all of it when what would be left is under 1.
float reduction_on_death(float corruption);

/// Whether a kill is between the two sides of one event, which charges the killer nothing: one of the two holds the
/// Attacker record (`attacker_record`) and the other the Defender record (`defender_record`) under the SAME instance guid,
/// in either direction. `killer_alignments` and `victim_alignments` are the two characters' alignment lists
/// (GameServer::pawn_alignments, whose instances are the event's guid). Two Attackers (or two Defenders) of one event, an
/// Attacker of one instance and a Defender of another, and a character outside the event on either side are not
/// opponents: the normal rules run. An alignment with no instance is written as the all-zero guid and names no event, so it
/// pairs with nothing. A record id of 0 (the design has no such record) makes the answer false.
bool event_opponents(const std::vector<protocol::emit::Alignment>& killer_alignments,
                     const std::vector<protocol::emit::Alignment>& victim_alignments, uint64_t attacker_record,
                     uint64_t defender_record);

/// The `Corruption_Tier` a character holding `corruption` stands in: Floor(EvalCurve(Corruption->CorruptionTier,
/// corruption)) of `design`, which is 0 at none and below 0.001, 1 for [0.001, 3), 2 from 3, 3 from 6, 4 from 12 and
/// 5 from 24 in the shipped data (docs/pvp-corruption.md "The stats"). A non-finite amount is 0. nullopt when `design`
/// has no Corruption->CorruptionTier curve.
std::optional<int> corruption_tier(const stats::StatDesignData& design, float corruption);

/// What an attacker of `attacker_tier` (`Corruption_Tier`) does to the damage it deals to a target: 1 -
/// EvalCurve(CorruptionTier->Dampening, tier) of `design` when `target_non_combatant`, the target standing
/// NonCombatant (green: neither Combatant nor Corrupted), else 1. Tier 0 is 1, and then the curve is not asked. The
/// target's tier is the PvP flag's (`PvpTier::NonCombatant`); a creature is no NonCombatant player. nullopt when the
/// blow needs the CorruptionTier->Dampening curve and `design` has none.
std::optional<float> damage_multiplier(const stats::StatDesignData& design, int attacker_tier,
                                       bool target_non_combatant);

/// How many entries a death drops to the pile: RandIntRange(min, max), both ends inclusive (items/loot_tables.h:25).
struct ItemDropRange {
    uint32_t min = 0;
    uint32_t max = 0;
};

/// The entries a death drops for a character of `corruption_tier` (`Corruption_Tier`): the two curves of `design` at the tier, rounded (docs/pvp-corruption.md:174-175) and
/// never below 0. The shipped numbers are min 0, 1, 2, 3, 3, 3 and max 0, 3, 3, 5, 5, 6 for tiers 0 to 5 (design/stat-curves.json:2979, :2925), and a curve holds its last
/// key beyond the tiers it lists. Tier 0 and below drops nothing and asks no curve. nullopt when a corrupted tier needs a curve `design` does not have.
std::optional<ItemDropRange> item_drop_range(const stats::StatDesignData& design, int corruption_tier);

/// Stat-penalty curve values of the Corruption_1 .. Corruption_5 debuffs (design/effect-records.json:14183-14300,
/// docs/pvp-corruption.md:510-518): Dampening (PhysicalMitigationRating, MagicalMitigationRating, MaxHealth, MaxMana),
/// MoveSpeedRedux (MoveSpeedMult), and DropRateAdditive (Player_Death_Resource_Drop).
struct CorruptionPenalties {
    float dampening = 0.0f;
    float move_speed_redux = 0.0f;
    float drop_rate_additive = 0.0f;
};
std::optional<CorruptionPenalties> corruption_penalties(const stats::StatDesignData& design, float corruption);

/// CorruptionReductionOnKillNPC (GameStatProfile 0x636A8AD25678, docs/pvp-corruption.md:210-212):
/// Clamp(baseRewardMult * baseXpMult * levelDeltaMult / 40.0, 0.0, 1.0).
float reduction_on_kill_npc(float base_reward_mult, float base_xp_mult, float level_delta_mult);

}  // namespace aoc::pvp::corruption_rules
