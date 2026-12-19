#pragma once

// A press of a held ability's next charge inside its own hold (#1561).
//
// `renews_hold` (abilities/animation_gate.h) reads every trigger of the held
// ability before the hold's `until` as the key still being down, and the
// server answers none of them. The first hold spans the ability's whole
// animation, and a use held to its fire sends no
// `ServerNotifyHeldAbilityCancelled` to let it go
// (docs/open-question-hold-ability-release.md). For an ability with one
// charge that changes nothing: a second use in the montage's tail is on
// cooldown anyway. `Ranger_ScatterShot` is the one held ability with more
// (`1 + SelectFloat(GetSkillPurchased(.. Ranger_Passive_ScatterShot_Multi ..))`,
// design/ability-definitions.json): the client fires its second charge after
// the first arrow is away, the server swallowed that press as a repeat, and
// the second shot played on the client and dealt nothing.

#include <cstdint>

#include "abilities/animation_gate.h"

namespace aoc::combat {

/// The use a hold stands for.
struct HeldUse {
    uint64_t ability_id = 0;  // `last_trigger_ability`
    int32_t instance = 0;     // its `ClientInstanceId`
    aoc::abilities::AnimationClock::time_point fills_at{};  // its cast's fill on the wall clock; epoch when unknown
};

/// Whether a trigger the hold reads as the key still down is a new use:
/// the same ability, another `ClientInstanceId` than the held use's, after
/// that use's cast has filled (the shot is away; nothing is held any more),
/// with a spare charge in the pool the held use spent from. Anything else
/// stays a repeat, as before.
bool presses_again(const HeldUse& held, uint64_t ability_id, int32_t instance, bool spare_charge,
                   aoc::abilities::AnimationClock::time_point now);

}  // namespace aoc::combat
