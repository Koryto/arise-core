#include "net/npc/mount_sprint.h"

namespace aoc::net {

std::optional<MountSprintUse> MountSprint::resume(uint64_t record, const protocol::emit::AbilityCooldown& window,
                                                  double now) {
    if (now >= window.ends) return std::nullopt;
    // Keyed and itemed as a trigger's entry is (an entry is the key before it plus one), with the times of the Dash
    // that opened the window rather than `now`: the client counts the grey down from the same end.
    MountSprintUse use;
    use.ended = take_out();
    use.key = ++key_;
    use.item = ++item_;
    use.cooldown = window;
    use.cooldown.ability_id = record;
    standing_ = Standing{use.item, use.cooldown.ends};
    return use;
}

}  // namespace aoc::net
