// AFK fishing's session clock (fishing_session.h, docs/fishing.md "The cycle").
#include "world/fishing/fishing_session.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::world::fishing {

const char* phase_name(Phase phase) {
    switch (phase) {
    case Phase::Waiting: return "Waiting";
    case Phase::Reeling: return "Reeling";
    case Phase::Ending: return "Ending";
    }
    return "?";
}

double Clock::extra_wait(std::mt19937& rng, double percent, double per_second) {
    if (!(per_second > 0) || !(percent > 0)) return 0.0;
    const double p = percent / 100.0;
    if (p >= 1.0) return 0.0;
    // U on (0, 1]: 1 - [0, 1). ln(1) = 0 draws k = 0, the roll that succeeds on its first evaluation.
    const double u = 1.0 - std::uniform_real_distribution<double>(0.0, 1.0)(rng);
    const double k = std::floor(std::log(u) / std::log(1.0 - p));
    // A cap far past anything the draw makes in practice (P(k > 5000) at 1 % is about 1e-22), so a broken
    // generator cannot park a session for ever.
    return std::min(k, 5000.0) / per_second;
}

void Clock::schedule(Session& s, double cycle_start, double duration, double extra) {
    s.phase = Phase::Waiting;
    s.cycle_started = cycle_start;
    s.duration = duration;
    s.last_extra = extra;
    s.loop_complete_at = cycle_start + duration + extra;
}

Due Clock::due(const Session& s, const Conditions& c, const FishingSettings& settings, double now) {
    Due out;
    if (s.phase == Phase::Ending) {
        if (now >= s.end_item_at) out.step = Step::EndItem;
        return out;
    }
    const auto end = [&](const char* reason) {
        out.step = Step::End;
        out.reason = reason;
        out.section = "AbilityEnd";
        return out;
    };
    if (c.dead) return end("died");
    if (settings.cancel_on_move && c.moving) return end("moved");
    if (settings.cancel_in_combat && c.in_combat) return end("in combat");
    if (!c.rod_worn) return end("the rod was taken off");
    if (s.rod_durable && c.rod_durability <= 0.0f) return end("the rod broke");
    if (!c.enabled || !settings.enabled) return end("fishing was switched off");
    if (s.phase == Phase::Waiting && now >= s.loop_complete_at) out.step = Step::LoopComplete;
    else if (s.phase == Phase::Reeling && now >= s.result_at) out.step = Step::Result;
    return out;
}

void Clock::after_loop_complete(Session& s, double now, double reel) {
    s.phase = Phase::Reeling;
    s.jump_at = now;
    s.result_at = now + std::max(0.0, reel);
}

void Clock::after_result(Session& s, double now, double next_duration, double extra, bool restart_at_result) {
    const double start = restart_at_result ? now : s.jump_at;
    schedule(s, start, next_duration, extra);
    // Never in the past: a duration shorter than the reel would otherwise bite again on the next tick before
    // anything else could be checked. It still bites at once -- that is what such a duration means.
    s.loop_complete_at = std::max(s.loop_complete_at, now);
}

void Clock::after_end(Session& s, double now, double delay, std::string reason, std::string section) {
    s.phase = Phase::Ending;
    s.end_item_at = now + std::max(0.0, delay);
    s.end_reason = std::move(reason);
    s.end_section = std::move(section);
}

}  // namespace aoc::world::fishing
