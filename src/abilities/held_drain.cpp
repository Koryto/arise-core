// Holds the bodies moved out of held_drain.h.
// The header's own file comment explains the thing.
#include "abilities/held_drain.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "abilities/animation_gate.h"

namespace aoc::abilities {

std::optional<HeldDrain> HeldDrains::start(uint64_t ability_id, int32_t instance, AnimationClock::time_point now) {
        auto replaced = stop(ability_id);
        HeldDrain drain;
        drain.ability_id = ability_id;
        drain.instance = instance;
        drain.started = now;
        drain.next_tick = now + kDrainTick;   // ignore_initial_tick
        running_[ability_id] = drain;
        return replaced;
    }

std::vector<uint64_t> HeldDrains::due(AnimationClock::time_point now) {
        std::vector<uint64_t> out;
        for (auto& [ability_id, drain] : running_) {
            if (now < drain.next_tick) continue;
            drain.next_tick += kDrainTick;
            if (drain.next_tick <= now) drain.next_tick = now + kDrainTick;
            out.push_back(ability_id);
        }
        return out;
    }

std::optional<HeldDrain> HeldDrains::release(int32_t instance) {
        for (auto it = running_.begin(); it != running_.end(); ++it) {
            if (it->second.instance != instance) continue;
            auto drain = it->second;
            running_.erase(it);
            return drain;
        }
        return std::nullopt;
    }

std::optional<HeldDrain> HeldDrains::stop(uint64_t ability_id) {
        const auto it = running_.find(ability_id);
        if (it == running_.end()) return std::nullopt;
        auto drain = it->second;
        running_.erase(it);
        return drain;
    }

std::vector<uint64_t> HeldDrains::running() const {
    std::vector<uint64_t> out;
    out.reserve(running_.size());
    for (const auto& entry : running_) out.push_back(entry.first);
    return out;
}

std::optional<HeldDrain> release_held(HeldDrains& drains, HeldAbility& holding, int32_t instance,
                                             AnimationClock::time_point now) {
    auto ended = drains.release(instance);
    if (ended) holding = let_go(holding, ended->ability_id, now);
    return ended;
}

bool moved(const std::array<double, 3>& from, const std::array<double, 3>& to) {
    double squared = 0;
    for (size_t axis = 0; axis < 3; ++axis) {
        const double step = to[axis] - from[axis];
        squared += step * step;
    }
    return squared > kMovedCm * kMovedCm;
}

void HoldRepeats::repeated(uint64_t ability, int32_t repeat_instance) {
        if (!ability_id || ability != ability_id) return;
        if (repeat_instance == instance) ++same;
        else { ++other; last_other = repeat_instance; }
    }

}  // namespace aoc::abilities
