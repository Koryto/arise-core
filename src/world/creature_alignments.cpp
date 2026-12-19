#include "world/creature_alignments.h"

#include <algorithm>
#include <fmt/format.h>

namespace aoc::world {

RelationshipSide CreatureAlignments::side(uint64_t actor, RelationshipSide class_side) const {
    if (const auto it = held_.find(actor); it != held_.end()) class_side.alignments = it->second;
    return class_side;
}

void CreatureAlignments::restore(uint64_t actor) {
    const auto it = held_.find(actor);
    if (it == held_.end()) return;
    const auto base = sink_.class_side(actor);
    if (!base) {
        held_.erase(it);
        return;
    }
    const auto before = side(actor, *base);
    held_.erase(it);
    sink_.changed(actor, before, *base);
}

std::string CreatureAlignments::change(uint64_t actor, uint64_t alignment, bool assign) {
    const char* verb = assign ? "AssignAlignment" : "UnassignAlignment";
    const auto base = sink_.class_side(actor);
    if (!base)
        return fmt::format("{} {:#x} on {:#x}: this server knows no class for that creature; nothing changed", verb,
                           alignment, actor);
    const auto before = side(actor, *base);
    auto now = before.alignments;
    const auto at = std::find(now.begin(), now.end(), alignment);
    if (assign) {
        if (at != now.end())
            return fmt::format("{} {:#x} on {:#x}: it holds it already; nothing changed", verb, alignment, actor);
        now.push_back(alignment);
    } else {
        if (at == now.end())
            return fmt::format("{} {:#x} on {:#x}: it does not hold it; nothing changed", verb, alignment, actor);
        now.erase(at);
    }
    held_[actor] = now;
    sink_.changed(actor, before, side(actor, *base));
    return fmt::format("{} {:#x} on {:#x}: it holds {} alignment(s) now", verb, alignment, actor, now.size());
}

}  // namespace aoc::world
