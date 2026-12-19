#pragma once
// A bar slot the client will act on when it is pressed (docs/abilities.md,
// "The hotbar: use type 1 fires, use type 2 does not" and "Prismatic Beam on
// the playtest (2026-09-30)").
//
// A player who drags a skill out of the tree gets a slot of use type 2
// (Skill): the ability the skill grants *and* the rank. The client writes it
// that way and sends it that way (ServerSetActionbarSlotUseData). Pressing it
// is another matter. `AAoCPlayerController::UseActionbarSlot` (protocol-ref)
// asks `CanEverUseActionbarSlot` (protocol-ref) first, and for use type 2 that
// only passes when {SkillRankId, 0x434767ee0d8559ec} is in the controller's
// `ULevelingComponent::SkillTreePurchasesFastMap`. When it is not, the press
// ends there: no RPC, no line in the client's own log. For use type 1
// (Ability) it asks only whether the ability id is in
// `UAoCAbilityComponent::KnownAbilities`.
//
// This server's playtest rule (AOC_ABILITY_RULES=playtest, the default) makes every class ability known without its
// tree node bought (`AbilityLoadout::Rules::Playtest`), so a skill whose rank
// the character does not hold -- Prismatic Beam at 10 points, Frostbolt --
// sits in the bar as a slot the client will never press. As use type 1 with
// the rank cleared, the same ability fires: that is the shape of the
// client's own working slots (bank 4, General_Sprint), and what the bar has
// been handed over as at login since 2026-09-13.
//
// The stored bar keeps the client's own spelling; this is a translation at
// the boundary, not a rewrite of what the player arranged.
#include "protocol/emit/actionbar_codec.h"
#include <vector>

namespace aoc::net {

/// EActionbarUseType::Ability and ::Skill.
inline constexpr uint8_t kActionbarUseAbility = 1;
inline constexpr uint8_t kActionbarUseSkill = 2;

/// Whether the client would press this slot only for a rank it holds: a
/// skill slot that names the ability its rank grants.
inline bool is_skill_slot(const aoc::protocol::emit::ActionbarSlot& slot) {
    return slot.use_type == kActionbarUseSkill && slot.ability_id != 0;
}

/// The slot as the ability its skill grants -- use type 1, no rank -- or the
/// slot unchanged when it is anything else (an ability already, an item, a
/// pet command, a cleared place, a skill slot that names no ability).
inline aoc::protocol::emit::ActionbarSlot firing_slot(aoc::protocol::emit::ActionbarSlot slot) {
    if (!is_skill_slot(slot)) return slot;
    slot.use_type = kActionbarUseAbility; // as the client's own working slots read
    slot.skill_rank_id = 0;               // and those carry no rank
    return slot;
}

/// Every slot of a bar through `firing_slot`.
inline std::vector<aoc::protocol::emit::ActionbarSlot> firing_slots(
        std::vector<aoc::protocol::emit::ActionbarSlot> bar) {
    for (auto& slot : bar) slot = firing_slot(slot);
    return bar;
}

} // namespace aoc::net
