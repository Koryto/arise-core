#pragma once
// What one of a creature's blows takes off a player, as retail computes it
// (docs/creatures-fight-back.md, "The damage formula").
//
// The game's own `DamageMod` (design/stat-formulas.json) is, for a creature
// striking a player,
//
//   -1 x Base x CalculateDamage x CalculateDamageMultiplier
//      x CalculateDamageAdditiveMultiplier x CalculateDamageCritical
//      x ContestedMit x Dampening x NPCLvPenaltyDmg x NPCLvPenaltyMit
//
// and its terms are natives of the client's DamageFormula.cpp (SEEN, objdump
// of game client):
//
//   calculate_damage       protocol-ref  the school's power (PhysicalPower or
//                                       MagicalPower; plus an element's
//                                       damage stat, which a creature has 0)
//   calculate_damage_mult  protocol-ref  PowerMult x DamageMult x the
//                                       school's PowerMult (x an element's)
//   add_mult               protocol-ref  1 + DamageAddMult + PowerAddMult +
//                                       the school's PowerAddMult
//   critical               protocol-ref  1, or the school's CriticalPower when
//                                       the hit carries Crit (flags & 1)
//   mitigation             protocol-ref  the target's school Mitigation x its
//                                       CriticalMitigation on a crit x its
//                                       BlockMitigation on a passive block
//                                       ((flags & 0x44) == 4)
//
// `Base` is the magnitude's coefficient, `NPCLvPenaltyMit` is 1 for a creature
// striking a player and `Dampening` is 1 for a creature (it reads the
// instigator's corruption). `DamageMod_ORIGINAL_RECIPE_MAMA_MIA` spells the
// same terms out in the design data's own script.
//
// So a blow is
//
//   coef x Power x PowerMult x DamageMult x SchoolPowerMult
//        x (1 + DamageAddMult + PowerAddMult + SchoolPowerAddMult)
//        x NPCLvPenaltyDmg x PlayerSchoolMitigation
//        [x CriticalPower x CriticalMitigation]  on a crit
//        [x BlockMitigation]                     on a passive block
//
// unrounded. `PowerMult` is the term this server never multiplied by: for a
// creature it is `NPC_PowerMultiplier`, the rank's damage boost at its level
// (0.3535 for a level 1 rank 0 creature, 1.55 for a rank 2 one at level 18),
// because NPC_Base sets CharacterType to -1. Checked against three retail
// blows whose attacker's ActorOpen is in the same capture (test_npc_damage):
// a level 12 rank 1 Minotaur_Berserker's AxeStrike for 45.983, a level 8
// Rabid's Fury for 9.147 and a level 1 Languid goblin's swing for 3.229.
//
// The school is the hit's own (`npc_hit_school`), and the chances of a miss,
// a crit and a passive block are the game stat profile's defaults --
// `EvalFormula(UniversalMissChance)`, `...BlockChance`, `...CriticalChance`
// (CacheDB 0x7f0e6d2, 0x7f0e70e, 0x7f0e74a; the profile's DefaultMissRate,
// DefaultBlockRate and DefaultCritRate, client type layout:
// 30383-30385, SEEN):
//
//   miss  = target school Evasion - instigator school Accuracy
//   crit  = instigator school CriticalChance - target school CriticalAvoidance
//   block = target school BlockChance
//
// Not here, because nothing a creature carries moves them: an element's own
// damage, multiplier and mitigation (BleedDamage, FireMitigation, ...), the
// penetration term (a creature's sheet reads 1 and retail's numbers match
// without it), and what effects standing on the creature hold on its
// multipliers.
//
// Nothing in here knows about GameServer: `land_npc_attack` and `npc_damage`
// (net/game_server/npc_attacks.inl) read the two sheets and the rolls, and
// this is the arithmetic, so test_npc_damage can hold it to retail packets.
#include "protocol/emit/hit_confirmation_codec.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

enum class NpcSchool : uint8_t { Physical, Magical };

inline const char* school_name(NpcSchool school) {
    return school == NpcSchool::Magical ? "magical" : "physical";
}

/// Which school each side of a blow is of.
///
/// * `power` is the instigator's side -- power and its multipliers, accuracy,
///   critical chance and critical power. The hit's Element tag, unless
///   `ability.PhysicalScalingOverride` or `ability.MagicalScalingOverride`
///   says otherwise (UniversalCriticalChance and UniversalMissChance read
///   `IsPhysical = (PhysicalTag || PhysicalOverride) && !MagicalOverride`).
/// * `defence` is the target's side -- mitigation, evasion, critical
///   avoidance and mitigation, block. Always the Element tag.
///
/// Physical wins a hit tagged both ways, as every one of those formulas
/// reads (`IsMagical && !IsPhysical`); no creature's hit is tagged both.
struct NpcHitSchool {
    NpcSchool power = NpcSchool::Physical;
    NpcSchool defence = NpcSchool::Physical;
    /// The hit carries Element.Physical or Element.Magical. Retail deals
    /// nothing for one that carries neither (GetHitInProgressDamageTags
    /// protocol-ref: 'Must be in the family of "Element.Physical" or
    /// "Element.Magical"'); this server keeps its old rule for it, the larger
    /// of the two powers on both sides, and the caller says so once.
    bool tagged = true;
    /// `ability.SwapStatScaling`: the larger of the two powers, Physical
    /// on equality (CL439850 146159BAE..146159BBC, COMISS/SETAE).
    bool swapped = false;
};

/// Whether `tags` carry `tag` itself or a child of it ("Element.Physical"
/// matches "Element.Physical.Bleed"), ignoring case as gameplay tags do.
bool has_tag(const std::vector<std::string>& tags, std::string_view tag);

/// The hit's schools, from its tags and the creature's two powers (which
/// only matter for a swapped or an untagged hit).
NpcHitSchool npc_hit_school(const std::vector<std::string>& tags, double physical_power, double magical_power);

/// One stat by its design name off one sheet; nothing when the sheet does
/// not carry it.
using NpcStatRead = std::function<std::optional<double>(std::string_view name)>;

/// What a blow reads off the creature's sheet, for the hit's power school.
struct NpcAttackerStats {
    double power = 0;
    double power_mult = 1;            // PowerMult (NPC_PowerMultiplier)
    double damage_mult = 1;           // DamageMult
    double school_power_mult = 1;     // PhysicalPowerMult / MagicalPowerMult
    double damage_add_mult = 0;       // DamageAddMult
    double power_add_mult = 0;        // PowerAddMult
    double school_power_add_mult = 0; // PhysicalPowerAddMult / MagicalPowerAddMult
    double accuracy = 0;              // PhysicalAccuracy / MagicalAccuracy
    double crit_chance = 0;           // PhysicalCriticalChance / MagicalCriticalChance
    double crit_power = 1;            // PhysicalCriticalPower / MagicalCriticalPower
    double penetration = 1;           // PhysicalPenetration / MagicalPenetration share (1 = none)
};

/// What a blow reads off the player's sheet, for the hit's defence school.
struct NpcTargetStats {
    double mitigation = 1;       // PhysicalMitigation / MagicalMitigation: the share that gets through
    double evasion = 0;          // PhysicalEvasion / MagicalEvasion
    double crit_avoidance = 0;   // PhysicalCriticalAvoidance / MagicalCriticalAvoidance
    double crit_mitigation = 1;  // PhysicalCriticalMitigation / MagicalCriticalMitigation
    double block_chance = 0;     // PhysicalBlockChance / MagicalBlockChance
    double block_mitigation = 1; // PhysicalBlockMitigation / MagicalBlockMitigation
};

/// The creature's stats for `school`. A multiplier that is not a positive
/// number reads as its base, 1, and an additive one that is not finite as 0:
/// a sheet that could not evaluate one must not make every blow vanish
/// (SERVER; no creature's sheet does, over 81300 class, level and rank
/// probes).
NpcAttackerStats npc_attacker_stats(const NpcStatRead& npc, NpcSchool school);

/// The player's stats for `school`. Mitigation that is not a positive number
/// is no mitigation -- a share of one -- as `DamageMath::sheet_mitigation`
/// has always read it; a missing chance is 0 and a missing multiplier 1.
NpcTargetStats npc_target_stats(const NpcStatRead& player, NpcSchool school);

/// The three chances, each clamped to [0, 1].
struct NpcHitChances {
    double miss = 0;
    double crit = 0;
    double block = 0;
};
NpcHitChances npc_hit_chances(const NpcAttackerStats& attacker, const NpcTargetStats& target);

/// What the rolls came to. A miss is nothing else: no capture has a miss
/// flag beside a crit or a block (scratch rolls.txt: flags 0, 1, 2, 4, 5, 6,
/// 8, 68-71 across every creature hit captured).
struct NpcHitRoll {
    bool miss = false;
    bool crit = false;
    bool block = false;   // passive: the target's own BlockChance
};

/// Whether a blow applies its hit's effects (round 2, stage 2.6): a hit and
/// a block do -- a blocked Bear_Bite still bleeds (retail packet 4828, Flags
/// 68) -- a miss does not (a missed Rabid_Fury_Last_Hit carries no item,
/// kill-many packet 437).
inline bool npc_blow_applies_effects(const NpcHitRoll& roll) { return !roll.miss; }

/// One draw of `rolls` for each chance: the miss first, and on a miss
/// nothing more; then the crit, then the passive block when `may_block` --
/// not under Guard, whose held block is its own (abilities/guard_block.h).
/// A crit and a block can both land (flag 5, seen eight times).
NpcHitRoll roll_npc_hit(const NpcHitChances& chances, bool may_block, std::mt19937& rolls);

struct NpcBlowInputs {
    double coefficient = 0;   // the magnitude's, at the creature's rank
    NpcAttackerStats attacker;
    NpcTargetStats target;
    double level_penalty = 1; // NPCLvPenaltyDmg
    /// damage.power_mult: the multiplier terms at all. Off is the old blow,
    /// coef x power x penalty x mitigation.
    bool multipliers = true;
    bool miss = false;
    bool crit = false;
    bool block = false;       // passive block
};

/// The blow, unrounded: what the confirmation's Value carries, before any
/// shield and before Guard. Nothing for a miss.
double npc_blow(const NpcBlowInputs& in);

/// The multiplier terms alone: PowerMult x DamageMult x SchoolPowerMult x
/// (1 + DamageAddMult + PowerAddMult + SchoolPowerAddMult).
double npc_blow_multiplier(const NpcAttackerStats& attacker);

/// `EHitFlag` for what the rolls came to and whether the blow killed:
/// Crit 1, Lethal 2, Block 4, Miss 8 (protocol/emit/hit_confirmation_codec.h).
uint8_t npc_hit_flags(const NpcHitRoll& roll, bool lethal);

/// Whether a blow on a player would have killed it: what got past its shield
/// (`amount` less `absorbed`) reached the last of the health it had before
/// the blow, whatever an unkillable effect then held it at
/// (`GameServer::health_floor`). That is the Lethal that
/// `Cleric_DefiantLight_Unkillable`'s reactions wait for (bug #15), so it is
/// asked of the health before the blow and never of what is left after the
/// floor. A blow of nothing never kills.
bool blow_would_kill(double amount, double absorbed, double health_before);

/// `EHitFlag` of a blow on a player as the player's own OwnerIsHit reactions
/// read it (`ReactionEvent::hit_flags`): the roll's (`npc_hit_flags`, with
/// Lethal by `blow_would_kill`), plus Guard's Block|ActiveBlock when the blow
/// was guarded (`block_with_guard`). A tick, a zone or `!hurt` rolls nothing
/// (`NpcHitRoll{}`), so Lethal is all they can carry.
uint8_t player_blow_flags(const NpcHitRoll& roll, bool guarded, bool would_kill);

/// `EHitFlag` of the share a redirect (Protect, Aegis) moved onto its Tank,
/// as the Tank's own OwnerIsHit reactions read it: Redirect, the bit every
/// redirect's own trigger refuses (`!HitFlagsContains(..., EHitFlag::Redirect)`,
/// design/redirect-records.json), and Lethal by `blow_would_kill`, all that
/// Defiant Light's save asks (bug #15). A share rolls nothing.
uint8_t redirect_share_flags(bool would_kill);

/// `EHitFlag` of a player's blow or tick on a creature, as the creature's
/// OwnerIsHit reactions and the player's OwnerHits read it
/// (`ReactionEvent::hit_flags`): Lethal on the one that killed, nothing else,
/// since this server rolls no crit, block or miss on a player's blow.
/// Retail confirms the killing blow and the killing tick flags=2
/// (aoc_summoner_ability_rotation_20260218_140035.pcap: Disintegrate at
/// 14.087 s, a Spirit Shred tick at 39.432). Unset, `GetHitFlags` refused,
/// and `Summoner_Hex_KillReset` -- Lethal, on the Hex mark -- never fired
/// (R3-5).
uint8_t creature_blow_flags(bool killed, bool crit = false);

/// The struck player's half of the blow's confirmation (`confirm_npc_hit`):
/// its flags, and the one stat mod on the damage record -- Value what the
/// blow came to, EffectiveValue what the player lost, both negative -- or
/// no stat mod at all for a miss, as every one of retail's 86 creature
/// confirmations flagged Miss carries none (scratch npc_hits.json). Flags
/// already on `target` (Guard's Block|ActiveBlock) are kept.
void npc_hit_target(protocol::emit::HitTarget& target, const NpcHitRoll& roll, bool lethal,
                    uint64_t damage_record, double computed, double taken);

/// A blow whose damage rides a hit its own hit fires in turn
/// (`NpcSwingLanding::recursive_hit_id`): the Clay Dunzenkell mages'
/// ChainShock_Hit, which moves nothing, and its ChainShockBounce_Hit, which
/// carries ChainShock_Damage. Retail confirms both, in one parameter, the
/// bounce right behind (Lance Feb 7, "Cinderclay Animyst", packets 278, 777,
/// 1636; instance ids one apart):
///
///   ChainShock_Hit        Instigator = Source = the mage, no stat mod, no
///                         roll flag, unnamed words (1, 0)
///   ChainShockBounce_Hit  Instigator the mage, Source the struck player
///                         (it bounces off them), the damage and the rolls'
///                         flags, ImpactNormal (0, 0, -1), unnamed (0, 0)
///
/// `blow` is the confirmation as built for a single hit -- its own hit, the
/// rolls' flags (`npc_hit_target`) and the damage -- and is made the first;
/// the second, with `carried_hit` as its record and `instance` as its id,
/// is returned. Guard's Block|ActiveBlock and bLock go on the first after
/// this (`block_with_guard`), and retail names bLock on the bounce as well
/// (packet 777).
protocol::emit::HitInstance npc_recursive_hit(protocol::emit::HitInstance& blow, uint64_t carried_hit,
                                              uint64_t instance);

/// A creature's blow on another creature as a third party is told of it
/// (docs/creature-ai.md, "Guards"): ClientHitConfirmations, Lance Feb 7
/// "Guard soldier FRIENDLY aggro" packets 380, 956 and 1110 -- the hit and
/// the ability's records, Instigator and Source the swinger, the struck
/// component the victim's own actor at its location, one stat mod on the
/// damage record (Value the blow, EffectiveValue the health it took) and the
/// rolls' flags, Crit|Lethal = 3 on a guard's killing crit; the unnamed words
/// an ability's hit's (1, 0). ImpactNormal is the unit vector from the victim
/// back to the swinger, actor to actor in 3D -- what all three captured
/// blobs carry against the guard's replicated position to the third decimal
/// (`impact_normal`).
protocol::emit::HitInstance npc_on_npc_hit(uint64_t instance, uint64_t hit_record, uint64_t source_type,
                                           uint64_t ability, const protocol::emit::FIntrepidNetworkGUID& attacker,
                                           const protocol::emit::FIntrepidNetworkGUID& victim, double x_cm,
                                           double y_cm, double z_cm, const NpcHitRoll& roll, bool lethal,
                                           uint64_t damage_record, double computed, double taken,
                                           std::optional<std::array<double, 3>> normal = std::nullopt);

/// One landing that strikes a rider and their mount: one confirmation, two
/// targets, the nearer one first (retail packets 6422 and 6845 of
/// aoc_tank_ability_rotation_20260203_165606). `primary` already carries one
/// actor the way `confirm_npc_hit` builds it. `second` is the other, with its
/// own location, normal and stat mod. `from_*` is the creature. A miss on
/// either side is not attached: the confirmation stays the one `primary`
/// already is. A tie keeps `primary` first.
protocol::emit::HitInstance npc_area_hit(protocol::emit::HitInstance primary, protocol::emit::HitTarget second,
                                         double from_x, double from_y, double from_z);

/// The unit vector from (x, y, z) to (to_x, to_y, to_z); nothing for two
/// points on top of each other.
std::optional<std::array<double, 3>> impact_normal(double x, double y, double z, double to_x, double to_y,
                                                   double to_z);

}  // namespace aoc::abilities
