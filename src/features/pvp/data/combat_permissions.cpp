#include "features/pvp/data/combat_permissions.h"

#include "world/relationships.h"

#include <fstream>

#include <nlohmann/json.hpp>

namespace aoc::pvp {

uint8_t combat_permissions(const CombatPermissionInputs& inputs) {
    using namespace world::combat_action;
    // Player override protocol-ref: invalid target -> 0; self or either
    // IsPvpSuppressed override -> Help. CL439850, native probe cited in
    // docs/cleric-fixes.md.
    if (!inputs.target_valid) return 0;
    if (inputs.same_actor) return kHelp;
    const bool hostile_pair = inputs.personal_hostility || inputs.can_retaliate;
    if (inputs.source_suppressed || inputs.target_suppressed) {
        return hostile_pair ? 0 : kHelp;
    }

    auto allowed = inputs.base_permissions;
    // protocol-ref: remove all three flagging masks only when
    // the character (or rider/owner) uses the force flag and it is clear.
    if (inputs.uses_pvp_force_flag && !inputs.pvp_force_flag) {
        const auto flagging = inputs.matched_flagging_actions
            | inputs.priority_agnostic_flagging_actions | inputs.unaffiliated_flagging_actions;
        allowed = static_cast<uint8_t>(allowed & ~flagging);
        // protocol-ref: restore only bits the base pair had.
        // The native code reads two controller bytes: +0x3491 at protocol-ref
        // (gates Harm, leaf 47) and +0x3492 at protocol-ref (gates Help, leaf 48),
        // protocol notes,144. They are the controller's
        // AccountPvpSettings flags (FInGameSettings at PC+0x33E8, CombatSettings
        // +0x20, PVP +0x89; client type layout,51247,51239), not
        // the pawn's current tier. No dump shows a native read of leaf 49
        // (FAccountPvpSettings::bMayHarmCombatantsWithNonTargetedAbilities at
        // +0x2, Assertions.inl:51227): #1585 applies it to the Harm bit below as
        // the rule's own reading, not as a decoded read.
        if (inputs.controller_present) {
            const bool base_harm = (inputs.base_permissions & kHarm) != 0;
            const bool harm_combatant = !inputs.require_force_to_harm_combatants
                && (inputs.targeted || inputs.may_harm_combatants_with_non_targeted_abilities);
            if (base_harm && (inputs.target_corrupted
                    || (inputs.target_combatant && harm_combatant)))
                allowed |= kHarm;
            if ((inputs.base_permissions & kHelp)
                && (!base_harm || (inputs.target_combatant && !inputs.require_force_to_help_combatants)))
                allowed |= kHelp;
        }
    }
    // Requested server policy for deliberate attacks. Retaliation stays
    // within authored Harm; native protection/suppression still wins. Only an
    // aimed hit retaliates: an untargeted cleave or sweep that clips the
    // attacker follows the Combatant rules above (leaf 47, force flag), or a
    // player who forced a hit on someone could walk into their swings at a
    // mob and flag them (docs/pvp-flag.md "Retaliation").
    if (inputs.can_retaliate && inputs.targeted) {
        allowed |= static_cast<uint8_t>(inputs.base_permissions & kHarm);
    }
    if (hostile_pair) {
        allowed &= static_cast<uint8_t>(~kHelp);
    }
    // protocol-ref: the final actor-specific protection branch
    // only removes Harm. It does not grant Help or turn a base 0/1/2 into 3.
    if (inputs.final_harm_veto) allowed &= static_cast<uint8_t>(~kHarm);
    return allowed;
}

std::optional<int> read_opt_in_protection_level(const std::filesystem::path& design) {
    std::ifstream input(design / "cleric-combat-settings.json");
    if (!input) return std::nullopt;
    const auto document = nlohmann::json::parse(input, nullptr, false);
    if (!document.is_object() || !document.contains("opt_in_protection_level")
        || !document["opt_in_protection_level"].is_number_integer())
        return std::nullopt;
    return document["opt_in_protection_level"].get<int>();
}

}  // namespace aoc::pvp
