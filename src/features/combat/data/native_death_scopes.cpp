#include "features/combat/data/native_death_scopes.h"

#include <stdexcept>

namespace aoc::world {

NativeDeathScopes::Token NativeDeathScopes::begin(bool stats_dead, uint64_t instigator) {
    if (++next_ == 0) throw std::overflow_error("native death scope token exhausted");
    const auto token = next_;
    objects_.emplace(token, Frame{stats_dead, instigator});
    stack_.push_back(token);
    return token;
}

bool NativeDeathScopes::owns_component(Token token) const {
    const auto found = objects_.find(token);
    return found != objects_.end() && !found->second.released;
}

std::optional<NativeDeathScopes::Death> NativeDeathScopes::release(
    Token object, bool stats_dead, const ActorValid& valid_actor) {
    const auto found = objects_.find(object);
    if (found == objects_.end() || found->second.released || stack_.empty())
        throw std::logic_error("native death scope object is not live");
    if (!valid_actor) throw std::invalid_argument("native actor validity reader is missing");
    auto& released = found->second;
    if ((!released.chosen || !valid_actor(released.chosen))
        && !released.started_stats_dead && stats_dead)
        released.chosen = released.instigator;
    const auto popped_token = stack_.back();
    stack_.pop_back();
    auto& popped = objects_.at(popped_token);
    popped.popped = true;
    std::optional<Death> result;
    if (!stack_.empty()) {
        //146166B10 copies a valid child cause over the parent's cause.
        auto& parent = objects_.at(stack_.back());
        //146166B10 first validates the parent's StatsComponent. A previously
        // destroyed scope object has had that pointer cleared14614FF91,
        // even if its object ID remains on the component stack. The object
        // being released now is cleared only AFTER this pop/merge.
        if (!parent.released && popped.chosen && valid_actor(popped.chosen))
            parent.chosen = popped.chosen;
    } else if (!popped.started_stats_dead && stats_dead) {
        // Runtime actor IDs that cannot resolve to a live object become
        // null at this API boundary. Native +20 is a raw pointer, copied
        // unchecked at14611E918; exact invalid-original consumption remains
        // a runtime integration limitation, not a weak-handle claim.
        result = Death{popped.chosen && valid_actor(popped.chosen) ? popped.chosen : 0};
    }
    released.released = true; //14614FF91: clear this object's component after pop
    // WorldState copies Character on publication. Keep only value IDs;
    // never keep native-style pointers to frames inside a copied value.
    const auto discard_if_finished = [&](Token token) {
        const auto entry = objects_.find(token);
        if (entry != objects_.end() && entry->second.released && entry->second.popped)
            objects_.erase(entry);
    };
    discard_if_finished(object);
    if (popped_token != object) discard_if_finished(popped_token);
    return result;
}

} // namespace aoc::world
