#pragma once

#include "features/combat/net/prepared_hit.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::abilities {
struct EffectRecord;
class EffectRecordCatalog;
class CrowdControlRecordCatalog;
}
namespace aoc::world { struct EffectUse; struct ReactionEvent; }

namespace aoc::net {
class EffectEngine;

// Actual native actor/ability/alignment state for this recipient. Unknown
// fields remain unknown; the reader requests only branches it reaches.
struct EffectApplicationState {
    uint64_t instigator_actor = 0;
    std::optional<bool> target_boss;
    std::optional<bool> target_base_character;
    std::optional<bool> instigator_base_character;
    std::optional<bool> target_dead;
    std::optional<bool> target_super_armour;
    // The alignment returned by native GetCharacterRelationshipInfo grants
    // noncombatant immunity. A known absent alignment supplies false.
    std::optional<bool> alignment_noncombatant_immunity;
    std::optional<bool> target_combatant;
    std::optional<bool> target_corrupted;
    // IsSnare's shipped client body is an all-false stub. Its retail server
    // answer is unavailable unless a verified authority adapter supplies it.
    std::optional<bool> incoming_snare;
    // Live standing entries in native order. Empty is known none.
    std::optional<std::vector<world::StatusEffect>> standing_effects;
};

// The definite NonCombatant crowd-control veto of native protocol-ref, for a crowd-control record that does not set
// bIgnoreNonCombatantImmunity (FCrowdControlRecordBase +0x338, client type layout): instigator and
// target are both characters, the target's resolved alignment of the pair sets bGrantNonCombatantCrowdControlImmunity
// (FCharacterAlignmentRecordBase +0x208, structs.hpp:28000; NonCombatant and NodeCitizen,
// design/character-relationships.json:343) and the target carries neither Combatant nor Corrupted. Boss and SuperArmour
// can only veto further, so this answer needs neither. An unknown input is no veto.
inline bool definite_noncombatant_cc_immunity(const EffectApplicationState& state) {
    return state.target_base_character == true && state.instigator_base_character == true
        && state.alignment_noncombatant_immunity == true
        && state.target_combatant == false && state.target_corrupted == false;
}

// Prepare: Immune2, then default/override resistance and standing resistance
// rows (Resisted1). Apply: ONLY current Immune2; no resistance reroll. The
// shared engine evaluator binds GetEffect() to the incoming record and keeps
// real source/target/hit/term context. Missing metadata or required live state
// returns nullopt and names the missing input for the runtime relay.
std::optional<uint8_t> price_effect_application(
    EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    const abilities::CrowdControlRecordCatalog& controls, const abilities::EffectRecord& incoming,
    uint64_t actor, const world::EffectUse& use, const world::ReactionEvent& event,
    const std::vector<std::pair<uint64_t, double>>& hit_terms, PreparedEffectPhase phase,
    std::chrono::steady_clock::time_point now, const EffectApplicationState& state,
    const std::function<uint16_t()>& draw_word, std::string* unavailable = nullptr);

} // namespace aoc::net
