#pragma once
// Which of a creature's swings it throws next, and how a throw is counted
// against the fight it belongs to (docs/abilities.md, "What the StateTrees
// say"; docs/open-defects.md, "A creature's special ability came round every
// fourth swing instead of on its StateTree timer").
//
// `NpcRotation` holds what a class can swing -- a plain cycle, and one group
// per StateTree timer -- and `world::NpcFight` holds the fight's own clock and
// counts. The choice between them is one rule, and the combat tick
// (net/game_server/npc_attacks.inl) and the tests that pin it call the same
// three functions here:
//
//  * `next_swing` -- a timer's own ability, ahead of the plain cycle, once its
//    cooldown has cleared on the fight's clock; unset until first asked, so a
//    fresh fight waits out the threshold before a first use rather than
//    opening with one, the way `UAoCSTT_Base::TaskStartTime` defaults to the
//    tree's own zero (client type layout
//    3152). The tree tries its special states before its plain ones
//    (`TrySelectChildrenInOrder`), so the first timer ready in the rotation's
//    own order wins.
//  * `count_throw` -- what a throw that began costs: a timer's own cooldown
//    starts again from now, whichever of its abilities it was, since one
//    `AoCSTT_Base` task arms it for the whole group; and the plain cycle
//    advances only when it is that one thrown, so a timer's turn never costs
//    the plain rotation an entry of it.
//  * `swing_in_flight` -- which swing a running use is, read back from those
//    counts.
//
// `NpcFight` only holds the numbers (`plain_swings`, `timer_since`,
// `timer_uses`, `current_timer`); which cooldown a throw counts against is
// decided here and nowhere else.
#include "abilities/npc_attack_catalog.h"
#include "world/npc_aggro.h"

namespace aoc::abilities {

/// The swing a fight throws next.
struct NextSwing {
    const NpcSwing* swing = nullptr;
    /// The timer group it comes from; null for a swing of the plain cycle.
    const NpcRotation::NpcTimerRotation* timer = nullptr;
    /// False for a class whose every ability is under a timer and every timer
    /// is still on its cooldown -- 77 of the 232 classes the reading finds one
    /// in: there is nothing to throw yet, and `swing` is only the first
    /// timer's first, so its reach can still bring the creature into range
    /// meanwhile and not leave it standing short of one the moment a cooldown
    /// clears.
    bool throwable = false;
};

/// The swing `fight` throws next out of `rotation`, at `now`. Starts the clock
/// of a timer group asked for the first time -- the one thing it writes -- so
/// a fresh fight does not open with its special. `rotation` must not be
/// empty (`NpcRotation::empty`); the server does not ask one that is.
NextSwing next_swing(world::NpcFight& fight, const NpcRotation& rotation,
                     world::NpcFight::Clock::time_point now);

/// Counts the throw of `next` that has begun at `now`: called once the swing
/// has started (`NpcAggro::begin_swing`), and not for one that did not.
void count_throw(world::NpcFight& fight, const NextSwing& next, world::NpcFight::Clock::time_point now);

/// The swing a use in flight is: the one before the count the throw made, for
/// the group `fight.current_timer` names or the plain cycle. A running
/// right-hand swing resolved against the left-hand record would land under the
/// wrong ability and end under the wrong one too. Only asked of a fight that
/// has thrown a swing of this rotation.
const NpcSwing& swing_in_flight(const world::NpcFight& fight, const NpcRotation& rotation);

}  // namespace aoc::abilities
