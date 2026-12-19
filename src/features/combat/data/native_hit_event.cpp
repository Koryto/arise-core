#include "features/combat/data/native_hit_event.h"

#include "protocol/emit/hit_confirmation_codec.h"

#include <algorithm>

namespace aoc::combat {
namespace {
bool valid(const NativeHitTarget& target) { return target.valid && target.actor; }
bool selected(const NativeHitTarget& target, const std::optional<uint64_t>& actor) {
    return !actor || (valid(target) && target.actor == *actor);
}
}

float NativeHitEvent::stat_value(uint64_t stat, std::optional<uint64_t> actor) const {
    // 146A5B6F0: sum all raw targets. 146A5BB00's actor overload skips
    // invalid components, then sums EVERY entry owned by that actor.
    float total = 0;
    for (const auto& target : targets) {
        if (!selected(target, actor)) continue;
        for (const auto& [id, value] : target.stat_mods)
            if (id == stat) total += value;
    }
    return total;
}

std::optional<float> NativeHitEvent::effective_stat_value(uint64_t stat, std::optional<uint64_t> actor) const {
    // Same native sums read EffectiveValue+0x0C:146A5ADE0/146A5B1F0.
    // A missing runtime measurement is not permission to copy Value+8.
    float total = 0;
    for (const auto& target : targets) {
        if (!selected(target, actor)) continue;
        bool measured = false;
        for (const auto& [id, value] : target.effective_stat_mods)
            if (id == stat) { total += value; measured = true; }
        if (!measured && std::any_of(target.stat_mods.begin(), target.stat_mods.end(),
                [stat](const auto& mod) { return mod.first == stat; })) return std::nullopt;
    }
    return total;
}

uint8_t NativeHitEvent::hit_flags(std::optional<uint64_t> actor) const {
    // 146A47250 / 146A474D0: first valid (matching) target, not an OR.
    for (const auto& target : targets)
        if (target.valid && (!actor || (target.actor && target.actor == *actor))) return target.flags;
    return 0;
}

std::optional<size_t> NativeHitEvent::target_index(int64_t index) const {
    // 146A47F9D..146A47FAF: negative/out-of-range indexes select the last
    // raw target. The caller resolves that entry's actual HitComp owner.
    if (targets.empty()) return std::nullopt;
    return index < 0 || static_cast<uint64_t>(index) >= targets.size()
        ? targets.size() - 1 : static_cast<size_t>(index);
}

std::vector<uint64_t> NativeHitEvent::reaction_actors() const {
    // 1463E5420(hit,false) then1462042E0: reject Redirect, retain Miss,
    // and de-duplicate actors while retaining their first position.
    std::vector<uint64_t> actors;
    for (const auto& target : targets)
        if (valid(target) && !(target.flags & protocol::emit::kHitRedirect)
            && std::find(actors.begin(), actors.end(), target.actor) == actors.end())
            actors.push_back(target.actor);
    return actors;
}

} // namespace aoc::combat
