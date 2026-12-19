#include "abilities/npc_swing_cycle.h"

#include <chrono>

namespace aoc::abilities {

NextSwing next_swing(world::NpcFight& fight, const NpcRotation& rotation,
                     world::NpcFight::Clock::time_point now) {
    NextSwing next;
    for (const auto& built : rotation.timers) {
        auto& since = fight.timer_since[built.task_identifier];
        if (since.time_since_epoch().count() == 0) since = now;
        const auto wait = std::chrono::duration_cast<world::NpcFight::Clock::duration>(
            std::chrono::duration<double>(built.threshold_seconds));
        if (now - since >= wait) { next.timer = &built; break; }
    }
    next.throwable = next.timer != nullptr || !rotation.swings.empty();
    next.swing = next.timer                 ? &next.timer->at(fight.timer_uses[next.timer->task_identifier])
                 : !rotation.swings.empty() ? &rotation.at(fight.plain_swings)
                                            : &rotation.timers.front().swings.front();
    return next;
}

void count_throw(world::NpcFight& fight, const NextSwing& next, world::NpcFight::Clock::time_point now) {
    if (next.timer) {
        fight.current_timer = next.timer->task_identifier;
        fight.timer_since[next.timer->task_identifier] = now;
        ++fight.timer_uses[next.timer->task_identifier];
    } else {
        fight.current_timer.clear();
        ++fight.plain_swings;
    }
}

const NpcSwing& swing_in_flight(const world::NpcFight& fight, const NpcRotation& rotation) {
    const auto* timer = fight.current_timer.empty() ? nullptr : rotation.timer_named(fight.current_timer);
    return timer ? timer->at(fight.timer_uses.at(fight.current_timer) - 1)
                 : rotation.at(fight.plain_swings - 1);
}

}  // namespace aoc::abilities
