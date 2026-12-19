#include "world/effect_clock_index.h"

#include <algorithm>

namespace aoc::world {

EffectWake EffectClockIndex::compute_wake(const std::vector<StatusEffect>& effects,
                                          bool alive,
                                          bool corpse_has_non_persisting_active) noexcept {
    EffectWake out;
    if (!alive && corpse_has_non_persisting_active) {
        out.next_expiry = TimePoint::min();
    }
    for (const auto& effect : effects) {
        if (!alive && !effect.survives_death()) {
            out.next_expiry = TimePoint::min();
        } else if (effect.expires.time_since_epoch().count() != 0) {
            if (!out.next_expiry || effect.expires < *out.next_expiry)
                out.next_expiry = effect.expires;
        }
        if (alive && effect.tick_seconds > 0.0 && effect.next_tick.time_since_epoch().count() != 0) {
            if (!out.next_tick || effect.next_tick < *out.next_tick)
                out.next_tick = effect.next_tick;
        }
    }
    return out;
}

void EffectClockIndex::schedule(uint64_t key, EffectWake wake) {
    if (!wake.next_expiry && !wake.next_tick) {
        state_.erase(key);
        maybe_compact();
        return;
    }
    auto& s = state_[key];
    if (wake.next_expiry) {
        s.expire_version = ++next_version_;
        s.has_expire = true;
        expire_heap_.push(HeapEntry{*wake.next_expiry, key, s.expire_version});
    } else {
        s.has_expire = false;
        s.expire_version = ++next_version_;
    }
    if (wake.next_tick) {
        s.tick_version = ++next_version_;
        s.has_tick = true;
        tick_heap_.push(HeapEntry{*wake.next_tick, key, s.tick_version});
    } else {
        s.has_tick = false;
        s.tick_version = ++next_version_;
    }
    maybe_compact();
}

void EffectClockIndex::remove(uint64_t key) {
    state_.erase(key);
    maybe_compact();
}

void EffectClockIndex::clear() {
    expire_heap_ = MinHeap{};
    tick_heap_ = MinHeap{};
    state_.clear();
}

void EffectClockIndex::prune_stale_expiries() {
    while (!expire_heap_.empty()) {
        const auto& top = expire_heap_.top();
        const auto it = state_.find(top.key);
        if (it != state_.end() && it->second.has_expire && it->second.expire_version == top.version)
            return;
        expire_heap_.pop();
    }
}

void EffectClockIndex::prune_stale_ticks() {
    while (!tick_heap_.empty()) {
        const auto& top = tick_heap_.top();
        const auto it = state_.find(top.key);
        if (it != state_.end() && it->second.has_tick && it->second.tick_version == top.version)
            return;
        tick_heap_.pop();
    }
}

void EffectClockIndex::maybe_compact() {
    // Discard accumulated stale heap entries when empty so memory never grows unboundedly.
    if (state_.empty()) {
        if (!expire_heap_.empty()) expire_heap_ = MinHeap{};
        if (!tick_heap_.empty()) tick_heap_ = MinHeap{};
    }
}

bool EffectClockIndex::has_due_expiry(TimePoint now) {
    prune_stale_expiries();
    return !expire_heap_.empty() && expire_heap_.top().due <= now;
}

bool EffectClockIndex::has_due_tick(TimePoint now) {
    prune_stale_ticks();
    return !tick_heap_.empty() && tick_heap_.top().due <= now;
}

std::vector<uint64_t> EffectClockIndex::pop_due_expiries(TimePoint now) {
    std::vector<uint64_t> out;
    while (true) {
        prune_stale_expiries();
        if (expire_heap_.empty() || expire_heap_.top().due > now) break;
        const auto top = expire_heap_.top();
        expire_heap_.pop();
        auto it = state_.find(top.key);
        if (it == state_.end() || !it->second.has_expire || it->second.expire_version != top.version)
            continue;
        it->second.has_expire = false;
        if (!it->second.has_tick) state_.erase(it);
        out.push_back(top.key);
    }
    if (out.size() > 1) std::sort(out.begin(), out.end());
    maybe_compact();
    return out;
}

std::vector<uint64_t> EffectClockIndex::pop_due_ticks(TimePoint now) {
    std::vector<uint64_t> out;
    while (true) {
        prune_stale_ticks();
        if (tick_heap_.empty() || tick_heap_.top().due > now) break;
        const auto top = tick_heap_.top();
        tick_heap_.pop();
        auto it = state_.find(top.key);
        if (it == state_.end() || !it->second.has_tick || it->second.tick_version != top.version)
            continue;
        it->second.has_tick = false;
        if (!it->second.has_expire) state_.erase(it);
        out.push_back(top.key);
    }
    if (out.size() > 1) std::sort(out.begin(), out.end());
    maybe_compact();
    return out;
}

}  // namespace aoc::world
