#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

namespace aoc::pvp {

/// Inputs already resolved for one source/target pair of actors. The base
/// permissions and matched alignment come from RelationshipCatalog; these
/// additional fields describe the actual actors, not their display names.
/// The native rule applies to every class: the functions cited in
/// combat_permissions.cpp are the player pawn's. Personal hostility is
/// the server policy requested for deliberate player attacks.
/// See docs/cleric-fixes.md for the native probe it was first read from.
struct CombatPermissionInputs {
    uint8_t base_permissions = 0;
    /// The target alignment from the winning pair (+0x200), even when the
    /// reverse lookup found that pair (protocol-ref / protocol-ref).
    uint8_t matched_flagging_actions = 0;
    uint8_t priority_agnostic_flagging_actions = 0;
    uint8_t unaffiliated_flagging_actions = 0;
    bool target_valid = true;
    bool same_actor = false;
    bool source_suppressed = false;
    bool target_suppressed = false;
    /// Source, rider or owner carries bUsesPVPForceFlag (+0xEE8).
    bool uses_pvp_force_flag = false;
    bool pvp_force_flag = false;
    bool controller_present = false;
    bool target_combatant = false;
    bool target_corrupted = false;
    /// FInGameSettings ctor protocol-ref writes 00/01/00 to the three PvP
    /// options at +0xA9..0xAB. A received account setting replaces this.
    bool require_force_to_harm_combatants = false;
    bool require_force_to_help_combatants = true;
    bool may_harm_combatants_with_non_targeted_abilities = false;
    /// Whether this check is for a directly aimed/targeted hit (true) or an
    /// untargeted hit such as an area, cleave, field tick, sweep or recursion
    /// (false). Retaliation opens Harm only for an aimed hit.
    bool targeted = true;
    /// The final native player/protection/affiliation branch was satisfied.
    /// This is not a synonym for a target merely carrying NonCombatant.
    bool final_harm_veto = false;
    /// Confirmed purposeful aggression exists between this non-party player
    /// pair (in either direction), so helpful/support actions are denied.
    bool personal_hostility = false;
    /// The source is the defender retaliating against a confirmed purposeful
    /// attacker, granting base Harm without requiring the PvP force flag --
    /// for a `targeted` hit only. It still denies Help either way.
    bool can_retaliate = false;
};

/// The ECombatAction bits (world::combat_action) the source may use on the
/// target after retail's force-flag, account-option and protection layers.
uint8_t combat_permissions(const CombatPermissionInputs& inputs);

/// `opt_in_protection_level` of design/cleric-combat-settings.json (the file
/// keeps its name; the key is GameSettings.PVP.OptInProtectionLevel, read by
/// native protocol-ref): a player at or below this level is protected from
/// Harm unless Combatant or Corrupted. nullopt when the file or the key is
/// missing or not an integer. Reads the file on every call; the caller caches.
std::optional<int> read_opt_in_protection_level(const std::filesystem::path& design);

}  // namespace aoc::pvp
