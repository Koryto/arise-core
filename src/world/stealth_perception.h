#pragma once
// Whether a creature can see through a player's stealth (docs/open-defects.md,
// "Creatures kept swinging at a stealthed player"; live test 2026-09-25 --
// that entry carries the rule's full evidence list; this comment does not
// repeat it).
//
// Settled from the client binary, CL439850: while
// `UCombatHelper::StealthPerceptionCheck(stealther, observer)` -- protocol notes
// client_routine.txt, reached from `execStealthPerceptionCheck`,
// protocol notes -- returns Detected or Hidden, every
// target picker on `UAIIntelligenceComponent` skips that player
// (protocol notes and its four siblings). A player
// who is not in stealth, or whose stealth is fully broken (Revealed), is
// targeted as normal.
//
// The four states (client type layout) come off two
// design formulas, both read GetOwner() as the stealther and GetTarget() as
// the observer (protocol notes):
//
//   design/stat-equations.json:1307 StealthDetection --
//     const facing = dotproduct(GetActorForward(observer),
//                                Normalize(GetLocation(stealther)-GetLocation(observer))) > 0.5;
//     const dist = GetDistanceBetween(stealther, observer);
//     const diff = StealthPerceptionLevel(observer) - StealthLevel(stealther);
//     InCamo || (facing && dist < Max(0, 1500 + diff*100)) || dist < diff*100
//
//   design/stat-equations.json:1312 StealthReveal -- the same shape, 750 and
//     -500 in place of 1500 and 0, and no InCamo term.
//
// `stats::ExpressionContext` has no vector type (stats/stat_expression.h:37-44
// carries a number, a record or a text and nothing else), so this is
// hand-computed rather than run through the text evaluator -- the same
// reading `NpcAggro`'s own `ThreatToTarget` already gets
// (src/net/game_server/npc_attacks.inl:42-60), and `GetDistanceBetween`'s own
// three-axis sqrt (world/npc_effect_context.h:534-538).
#include "world/status_effects.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

/// client type layout (`EStealthPerceptionState`).
enum class StealthPerceptionState : uint8_t { Observed = 0, Revealed = 1, Detected = 2, Hidden = 3 };

/// StealthDetection's own `InCamo` term (design/stat-equations.json:1307):
/// `GetEffectCount(stealther, Ranger_Camouflage) > 0`.
inline constexpr uint64_t kRangerCamouflageEffectId = 0x5429e59e6f790003ULL;  // design/effect-records.json:28859

/// The effects that put a character in stealth, by name.
/// `FEffectRecordBase::bAppliesStealth` (+0x655, client type layout:
/// 25881) is not in design/effect-records.json -- no record here carries a
/// flag or a tag for it -- so this is a name list. The client's own design
/// database has the flag, and these three are exactly the records it sets it
/// on (docs/open-defects.md:12068).
///
/// `Bandit_Rogue_Stealth`, the NPC copy (design/effect-records.json:3574),
/// and `Rogue_UmbralCloak` (:31741) were on this list; neither belongs.
/// Nothing applies `Bandit_Rogue_Stealth` to anybody in the exported ability
/// data -- its only other mention is `Bandit_Rogue_Stealth_AbilityBreak`'s
/// own `removes` (:80513-80519) -- and the only reader of this list is
/// `is_stealthed` below, asked of a *player's* own snapshot
/// (`GameServer::tick_npc_attacks`), which an NPC's own status never feeds.
/// `Rogue_UmbralCloak` is a plain 8 s buff with one stat mod,
/// `Rogue_UmbralCloak_MagicEva` (:31741-31755); its only "stealth" is a
/// different record, the on-hit reaction `Rogue_UmbralCloak_Stealth`
/// (:71336-71348), which removes the caster's own `Rogue_Advantage` and
/// applies nothing (docs/open-defects.md:4340-4341 is about that reaction, not
/// about this effect granting stealth).
inline constexpr uint64_t kSummonerPhaseOutEffectId = 0x5429e85ec6b81e91ULL;  // design/effect-records.json:36355
inline constexpr uint64_t kMageArcaneEyeRevealEffectId = 0x5429e7c07e3802d8ULL;  // design/effect-records.json:24058
// The client's Effect record sets bAppliesStealth (docs/open-defects.md:12068). Its
// SupressNameplate / SupressClickTargeting / SupressTabAndSoftTargeting
// expressions are empty, same as Rogue_Stealth and Ranger_Camouflage: the
// hide is this flag, not a separate always-suppress. StatusVFX is None.
inline constexpr uint64_t kStealthEffectIds[] = {
    0x5429e751afa80138ULL,      // Rogue_Stealth (design/effect-records.json:31814)
    kRangerCamouflageEffectId,  // Ranger_Camouflage, see above
    kSummonerPhaseOutEffectId,  // Summoner_PhaseOut, see above
};
inline bool grants_stealth(uint64_t effect_record) {
    return std::find(std::begin(kStealthEffectIds), std::end(kStealthEffectIds), effect_record)
        != std::end(kStealthEffectIds);
}
inline bool is_stealthed(const std::vector<StatusEffect>& effects) {
    return std::any_of(effects.begin(), effects.end(),
                       [](const StatusEffect& on) { return grants_stealth(on.record); });
}
inline bool is_revealed_from_stealth(const std::vector<StatusEffect>& effects) {
    return std::any_of(effects.begin(), effects.end(),
                       [](const StatusEffect& on) { return on.record == kMageArcaneEyeRevealEffectId; });
}
inline bool is_stealthed_to_observers(const std::vector<StatusEffect>& effects) {
    return is_stealthed(effects) && !is_revealed_from_stealth(effects);
}
inline bool in_camouflage(const std::vector<StatusEffect>& effects) {
    return std::any_of(effects.begin(), effects.end(),
                       [](const StatusEffect& on) { return on.record == kRangerCamouflageEffectId; });
}
/// Everything a character has standing, on either list: the engine's
/// `status_effects` and the ability path's `ability_effects`, merged as
/// `CharacterSnapshot::all_effects` -- or `status_effects` alone where the
/// ability path holds nothing and that list is left empty
/// (world/character.h). The one list both readers of "is this character in
/// stealth" ask -- `bInStealth` to the client (`GameServer::replicate_stealth`)
/// and a creature's perception (`tick_npc_attacks`) -- so the two cannot
/// disagree: the client used to be told only of `Rogue_Stealth`, by name,
/// on either list, while creatures read both stealth records on the
/// engine's list alone, so a camouflaged Ranger was lost by creatures and
/// never shown stealthed, and a Rogue_Stealth held only on the ability path
/// for the moment before `Rogue_Stealth_Apply` landed read as stealthed to
/// the client and not to creatures (merge of develop, 2026-09-27). A
/// template, so this header need not include world/character.h.
template <class Snapshot>
const std::vector<StatusEffect>& standing_effects(const Snapshot& character) {
    return character.all_effects.empty() ? character.status_effects : character.all_effects;
}

/// Where the observer (the creature) and the stealther (the player) stand,
/// in centimetres, and which way the observer faces (yaw, degrees; pitch and
/// roll are always 0, world/npc.h:72).
struct StealthGeometry {
    double observer_x = 0, observer_y = 0, observer_z = 0;
    double observer_yaw_deg = 0;
    double stealther_x = 0, stealther_y = 0, stealther_z = 0;
};

/// The one piece of geometry `StealthDetection` and `StealthReveal` both
/// read off a `StealthGeometry`: how far apart the two stand, and whether
/// the observer faces the stealther.
/// `dotproduct(GetActorForward(observer), Normalize(stealther-observer))`:
/// the forward vector has no z (the observer never pitches), so its dot
/// with a normalized 3D direction is this projection over the full 3D
/// distance -- the same forward-axis reading `targeting_catalog.h`'s own
/// cone check uses (`contains`, abilities/targeting_catalog.h:82-83).
struct StealthRange { double dist; bool facing; };
StealthRange stealth_range(const StealthGeometry& at);

/// design/stat-equations.json:1307 StealthDetection. `diff` is the
/// observer's StealthPerceptionLevel minus the stealther's StealthLevel.
bool stealth_detection(const StealthGeometry& at, double diff, bool in_camo);

/// design/stat-equations.json:1312 StealthReveal -- the same shape, 750 and
/// -500 in place of 1500 and 0, and no InCamo term.
bool stealth_reveal(const StealthGeometry& at, double diff);

/// `state = 3 - Detection - Reveal` (protocol notes),
/// Reveal only evaluated once Detection has passed
/// (protocol notes, the `je` that skips it).
inline StealthPerceptionState perception_state(const StealthGeometry& at, double diff, bool in_camo) {
    if (!stealth_detection(at, diff, in_camo)) return StealthPerceptionState::Hidden;
    return stealth_reveal(at, diff) ? StealthPerceptionState::Revealed : StealthPerceptionState::Detected;
}

/// Whether a stealthed player is a target at all: `state <= Revealed`, what
/// every target picker in the probe asks instead of the state itself (`> 1`
/// is skipped, protocol notes) -- not stealthed,
/// or fully Revealed. Corrected from the first reading of the probe --
/// "Detection or Reveal" -- a player who is only Detected still counts as
/// unperceived.
inline bool perceived(const StealthGeometry& at, double diff, bool in_camo) {
    return perception_state(at, diff, in_camo) <= StealthPerceptionState::Revealed;
}

/// The observer's StealthPerceptionLevel. CombatStats' own expression is
/// `GetCharacterLevel(GetInstigator())` (design/stat-initializers.json:1351,
/// 2186-2188), and every loaded NPC runs CombatStats
/// (world/monster_catalog.h:335-337) -- except the node guards, whose
/// `NPC_Elite_Scalar_Guard_Overtuned` list overrides it to a flat 1000
/// (design/stat-initializers.json:3543, 3706-3707).
inline double npc_stealth_perception_level(const std::string& stat_scaling, int32_t level) {
    return stat_scaling == "NPC_Elite_Scalar_Guard_Overtuned" ? 1000.0 : static_cast<double>(level);
}

}
