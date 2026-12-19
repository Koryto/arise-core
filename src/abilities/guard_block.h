#pragma once
// What holding `General_Guard` does to a creature's blow (docs/abilities.md,
// "Guard blocks a creature's blow").
//
// Two protocol observations show it, and they agree to the fourth decimal:
// "aoc character active BLOCK action mode damage taken" (pcap_zip_all.zip,
// a Hawk pecking a player who holds Guard) and the tank rotation
// aoc_tank_ability_rotation_20260203_165606.pcap (captures.zip, a Bear, a
// Minotaur and a Bear_Pound on a tank who holds it). Every blow either
// player took while Guard was held -- seven in all -- came back the same way:
//
// - Blocked, every one. Retail's confirmation says so on the target:
//   `Flags` Block|ActiveBlock (0x44), and one hit mod, `bLock`, owned by
//   the player holding Guard -- 192 bytes where the unblocked peck was 168
//   (wire trace frames 502 and 739; tank 5446, 5452, 5675, 5677 and 5690).
//   Nothing exported for Guard raises `BlockChance`; the block comes from
//   the Guard montage's defense state in native code. The shipped
//   CM_M_ABLT_Shield_Block_Notify_Montage's DefenseStates array has
//   DEF_FrontalGuard, Angle90 (Pak export, 2026-10-26; docs/tank-fixes.md).
//   The arc is `guard_in_arc` (docs/guard-arc-native.md): 90 degrees each
//   side of the facing, measured to the hit's Source. `guard_blocks` is the
//   hold; the callers ask both.
// - Smaller by the target's own block mitigation. Blocked Value divided by
//   the player's replicated `PhysicalBlockMitigation` gives back the
//   unblocked Value to about 1e-4 every time: Bear_RightSwing -125.573 ->
//   -79.406, AxeStrike -144.024 -> -91.073, EarthSplit and Bear_Pound
//   -363.19 and -444.886 -> -229.663 and -281.324 at the tank's 0.632350;
//   the Hawk's 63.4104 -> 42.6426 at the player's 0.672487. Guard's own
//   `General_Guard_Mitigation` is in that figure -- x0.95 on
//   `BlockMitigation` while it stands (`StatSheet::resolve`).
// - Paid for in Stamina, and not through the confirmation. The id of
//   `General_Guard_StaminaHit` is in no packet; the Stamina arrives as a
//   plain stat delta in the same packet as the hit. Its magnitude has no
//   value in the export (the exporter drops text over 400 characters), so
//   the amount is fitted, below.
// - Answered by Guard's own reaction. `General_Guard_Block_Reaction` fires
//   on a hit carrying the Block flag (design/effect-reactions.json:2430) and
//   its `General_Guard_Block_Reaction_SelfHit` goes out in the same
//   parameter as the blow: 152 bytes, the player hitting themself with a
//   reaction's record, no stat, no flag, both unnamed words clear. Its other
//   hit, `General_Guard_IronReprieve_Hit`, is gated on a skill and never
//   appears as a confirmation in either capture, so it is not sent.
//
// What the server does not invent, because nothing captured or exported
// says it: a guard break at zero Stamina --
// `General_Guard_GuardBreak_Hit` needs Stamina below zero, which the stat's
// `value_min` of 0 rules out, and no capture gets near zero.
//
// The passive roll (Flags 0x04 alone, the tank's 23 of 116 incoming hits) is
// not Guard's: it is the stat profile's DefaultBlockRate,
// `EvalFormula(UniversalBlockChance)` -- the target's school BlockChance --
// rolled with the miss and the crit in abilities/npc_damage.h, and only
// while Guard is not held (2026-10-04).
//
// Nothing in here knows about GameServer. The decision and the arithmetic,
// and how `land_npc_attack` puts them together (`guard_blow`), are here so
// that `test_guard_block` can pin them to the captured numbers, and the
// confirmation's two changes are here so that
// `test_hit_confirmation_codec` can hold them to frame 502 byte for byte.
#include "abilities/held_drain.h"
#include "abilities/reaction_catalog.h"
#include "protocol/emit/hit_confirmation_codec.h"
#include "world/character.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::abilities {

/// `General_Guard` (design/ability-definitions.json:17711).
inline constexpr uint64_t kGeneralGuard = 0x621f69885678ULL;

/// Stamina a blocked blow costs, per whole of the holder's MaxHealth the
/// blow would have taken unblocked: 0.75 Stamina per 1% of max health.
///
/// Fitted, not read. Seven blocked blows on two characters fit
/// `75 x unblocked / MaxHealth` to about 1e-5: 1.659378 for the Hawk's
/// 63.4104 against a MaxHealth of 2866 (inferred: 2821.113 after the peck
/// before Guard, plus its 44.887), and 1.177689, 1.350731, 3.406189 and
/// 4.172371 for 125.5728, 144.0237, 363.1902 and 444.8865 against the
/// tank's replicated 7997 (frame 3319). The per-character figures the first
/// reading found -- 0.014831 and 0.038914 per point of damage taken -- are
/// this constant over MaxHealth x PhysicalBlockMitigation.
///
/// Both characters had a MaxStamina of 110 and a shield (un-Guarded
/// BlockMitigation 0.75), so 75 could as well be 100 x BlockMitigation or
/// 0.682 x MaxStamina. For a shieldless Guard, or one with another Stamina
/// pool, this is an extrapolation; the server logs its inputs so a capture
/// of one can settle it.
inline constexpr double kGuardStaminaPerHealthFraction = 75.0;

/// Guard's frontal arc, in degrees each side of the defender's facing:
/// 90 degrees (a 180-degree half-circle in front of the character).
///
/// The retail animation montage `CM_M_ABLT_Shield_Block_Notify_Montage`
/// exports `AoCAnimNotifyState_DefenseState_1` with `DEF_FrontalGuard = 2`
/// and `Angle: 90` (docs/tank-fixes.md, Pak export 2026-10-26). Native
/// `FCombatConstants::CalcHitTargetInst` (protocol-ref, protocol-ref)
/// takes the largest Angle of the active defense states and blocks when the
/// off angle, less the Source capsule's subtended angle, is strictly below
/// it (docs/guard-arc-native.md, "The gate").
inline constexpr double kGuardArcDeg = 90.0;

/// How far off the defender's facing the hit's Source stands, in degrees:
/// 0 directly in front, 90 to the side, 180 directly behind.
///
/// Native protocol-ref / protocol-ref (docs/guard-arc-native.md, "The angle")
/// takes the 2D angle between the facing and `dx, dy`, subtracts the
/// Source capsule's subtended angle `atan(radius / 3D_distance)` and floors
/// at 0. At zero distance there is no capsule term and the angle is 90.
/// `facing_deg` is the actor's yaw, standing in for native's mesh rotation
/// less the base rotation offset; the two agree while the mesh sits at its
/// base offset. The 180 for a value that is not finite is ours, defensive.
double guard_off_angle_deg(double facing_deg, double dx, double dy, double dz,
                           double instigator_radius_cm = 0.0);

/// Whether Guard covers an incoming blow arriving at `off_angle_deg` off
/// the defender's facing: the arc (`kGuardArcDeg`), strictly greater than
/// the off angle, as the native compares it. A blow exactly on the edge is
/// not blocked.
bool guard_covers(double off_angle_deg);

/// The one place the arc is decided: whether the hit's Source stands inside
/// Guard's frontal arc of the defender. Every site that confirms a blow as
/// guarded asks this and `guard_blocks`, and none keeps its own copy
/// (test_guard_block pins the call sites).
///
/// The Source is not the character: a direct ability's is the character, so
/// its position and capsule radius (`world::kPlayerCapsuleRadiusCm`, or a
/// creature's body radius); a lingering zone's or a projectile's is that
/// actor, so its own position and radius 0 (docs/guard-arc-native.md, "The
/// other actor is the Source"). A Miss is never guarded: the caller does not
/// ask.
bool guard_in_arc(double facing_deg, const std::array<double, 3>& defender, const std::array<double, 3>& source,
                  double source_radius_cm);

/// Whether a blow on this character is blocked: `General_Guard` is held.
///
/// The drain is the one thing that follows the hold exactly. It starts with
/// the confirmed use and ends on the release naming it, a fresh press,
/// death or relog (held_drain.h); `ClientState::holding` lapses after
/// about 1.45 s of a Guard press unless repeats renew it, and
/// `last_trigger_ability` is whatever was used last. The defense-state
/// notify opens at 0.004130766 s and spans the whole hold (montage notify
/// 0.004130766..1.1677171, docs/tank-fixes.md), so the hold is the window.
inline bool guard_blocks(const HeldDrains& drains) {
    return drains.find(kGeneralGuard) != nullptr;
}

/// What a blocked blow takes: the unblocked amount times the target's
/// block mitigation -- `PhysicalBlockMitigation`, or `MagicalBlockMitigation`
/// for a blow of magical power, which is the design's
/// `DamageMod_ORIGINAL_RECIPE_MAMA_MIA` and has no captured blow to check it
/// against. A mitigation outside 0..1, or none at all, is not trusted to
/// make a blow bigger or negative.
double blocked_amount(double unblocked, double block_mitigation);

/// What a blocked blow costs in Stamina, from what it would have taken
/// unblocked -- before the block and before any shield, since every
/// captured blocked blow had Value equal to EffectiveValue and so cannot
/// say which. Zero for a character with no MaxHealth to measure against.
inline double guard_stamina_cost(double unblocked, double max_health) {
    if (!(unblocked > 0) || !(max_health > 0)) return 0;
    return kGuardStaminaPerHealthFraction * unblocked / max_health;
}

/// What a blocked blow is multiplied by: the target's own
/// (design/stat-definitions.json).
inline constexpr uint64_t kPhysicalBlockMitigationStat = 0x5429e464fb250009ULL;
inline constexpr uint64_t kMagicalBlockMitigationStat = 0x5429e464fb26000aULL;

/// What of a blocked blow gets through, off the target's own sheet:
/// `PhysicalBlockMitigation`, or `MagicalBlockMitigation` for a blow of
/// magical power, the same pair `DamageMod_ORIGINAL_RECIPE_MAMA_MIA` picks
/// between. Guard's x0.95 is already in it while Guard's effect stands.
/// One -- nothing blocked -- when the sheet does not carry the stat.
double block_mitigation_of(const std::vector<world::StatValue>& sheet, bool magical);

/// A creature's blow as it lands on a player: whether Guard blocked it,
/// the block mitigation that did, what is dealt and what the block costs.
struct GuardedBlow {
    bool guarded = false;
    double mitigation = 1.0;     // the block mitigation used; 1 when not blocked
    double amount = 0;           // what is dealt: as computed, or whole and at least 1
    double stamina_cost = 0;     // Stamina the block costs; 0 when not blocked
};

/// How `land_npc_attack` puts one together, out here so that
/// test_guard_block can hold every input to the one it belongs to: the
/// hold decides, the blow's school picks the mitigation, and the Stamina is
/// costed from the unrounded, unblocked blow -- the figure the cost was
/// fitted to, not what got through.
///
/// `fractional` (creature-ai.json `damage.fractional`) deals the amount as
/// computed: retail's Value and EffectiveValue are fractions, and a player's
/// Health drops by the fraction (-3.229 for the Languid goblin's swing,
/// -9.002, -2.214). Off is this server's old whole number of at least one,
/// which at the low levels' 2-4 a blow was a 10-30% error on every hit.
///
/// `unblocked` is what `npc_damage` came to, and more than nothing: a blow
/// of nothing is the caller's to refuse before it gets here.
///
/// `in_arc` is whether the blow comes inside Guard's frontal arc
/// (`guard_covers`); one from outside it is not guarded, whatever is held.
GuardedBlow guard_blow(const HeldDrains& drains, double unblocked, bool magical,
                       const std::vector<world::StatValue>& sheet, double max_health,
                       bool fractional = false, bool in_arc = true);

/// The records a blocked blow names, read by name out of the reactions of
/// the `General_Guard` effect (design/effect-reactions.json) rather than
/// written down here: `bLock` 0x5429e669805d0000, `General_Guard_Block_Reaction`
/// 0x5429e6b3bdd70066 and its `General_Guard_Block_Reaction_SelfHit`
/// 0x5429e6b3bef90131. A zero is a record the catalog did not have.
struct GuardBlockRecords {
    uint64_t hit_mod = 0;
    uint64_t reaction = 0;
    uint64_t self_hit = 0;
    bool complete() const { return hit_mod && reaction && self_hit; }
};

GuardBlockRecords guard_block_records(const ReactionCatalog& catalog, uint64_t guard_effect);

/// A blow's confirmation, marked blocked by Guard: Block|ActiveBlock, and
/// `bLock` owned by the player it landed on -- the struck component, which
/// for a creature's blow is the player's own actor (`confirm_npc_hit`).
/// Without a `bLock` record the flags still go: tank frames 4864 and 4899
/// are Block|ActiveBlock with no hit mod at all (Tank_Reflect's), so the
/// client takes that form.
inline void block_with_guard(protocol::emit::HitInstance& blow, const GuardBlockRecords& records) {
    blow.target.flags |= protocol::emit::kHitBlock | protocol::emit::kHitActiveBlock;
    if (records.hit_mod) blow.target.hit_mods.push_back({records.hit_mod, blow.target.component});
}

/// Guard's reaction to a blocked blow, as its own confirmation to go in the
/// same parameter: the player is instigator, source and struck component,
/// at the blow's impact location, with no stat mod, no flag and both unnamed
/// words clear -- frame 502's second blob, and every tank frame's.
///
/// Its `ImpactNormal` is left to the codec's default, as the blow's is.
/// Retail's is a horizontal unit vector that stayed (0.598238, -0.801319, 0)
/// through five blows from three attackers on the tank, which reads like
/// the player's facing; that is an inference and is not sent.
///
/// Nothing when the reaction's records are not known.
std::optional<protocol::emit::HitInstance> guard_block_reaction(
        const protocol::emit::HitInstance& blow, const GuardBlockRecords& records, uint64_t instance);

}  // namespace aoc::abilities
