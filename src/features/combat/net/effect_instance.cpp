#include "features/combat/net/effect_instance.h"
#include "world/npc_effect_owner.h"

#include <algorithm>

namespace aoc::combat {

aoc::protocol::emit::EffectInstance effect_instance(
        const aoc::world::StatusEffect& effect, double start_time, float duration, float tick_time,
        const EffectSourceLookup& sources) {
    aoc::protocol::emit::EffectInstance entry;
    entry.instance_id = effect.item;
    entry.record_id = effect.record;
    entry.start_time = start_time;
    entry.duration = duration;
    entry.tick_time = tick_time;
    entry.stacks = std::max(1, effect.stacks);
    entry.source_node = effect.source_node;
    auto guid = sources.player ? sources.player(effect.instigator) : std::nullopt;
    if (!guid && sources.npc)
        if (const auto actor = aoc::world::npc_owner_actor(effect.instigator))
            guid = sources.npc(*actor);
    if (guid) {
        entry.instigator = *guid;
        entry.source = *guid;
    }
    return entry;
}

}  // namespace aoc::combat
