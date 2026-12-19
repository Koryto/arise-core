// Holds the bodies of features/metrics/net/server_load.h; its file comment explains the thing.
#include "features/metrics/net/server_load.h"

#include "features/metrics/data/server_metrics.h"

#include <algorithm>
#include <cmath>
#include <string>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::metrics {

void CreatureTally::add(bool alive, bool fighting, Walk walk, bool scanned) {
    ++tiers_.total;
    if (!alive) {
        ++tiers_.dead;
        return;
    }
    ++tiers_.alive;
    if (fighting) {
        ++tiers_.combat;
        return;
    }
    if (walk == Walk::Returning) {
        ++tiers_.returning;
        return;
    }
    if (walk == Walk::Walking) {
        ++tiers_.walking;
        return;
    }
    if (scanned) ++tiers_.idle;
}

void ServerLoad::lap(TickPart part) {
    const auto now = Clock::now();
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - last_).count();
    g_metrics.tick_part_ns[static_cast<size_t>(part)].fetch_add(static_cast<uint64_t>(ns), std::memory_order_relaxed);
    pass_ns_[static_cast<size_t>(part)] += ns;
    last_ = now;
    if (profile_.begun()) profile_.lap(part, now);
}

ServerLoad::Clock::time_point ServerLoad::between(TickPart part, Clock::time_point since) {
    const auto now = Clock::now();
    g_metrics.tick_part_ns[static_cast<size_t>(part)].fetch_add(
        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - since).count()),
        std::memory_order_relaxed);
    return now;
}

void ServerLoad::end() { end(Clock::now()); }

void ServerLoad::end(Clock::time_point now) {
    if (profile_.begun()) profile_.end(now);
    if (start_ == Clock::time_point{} || now - start_ <= kSlowPass) return;
    for (size_t i = 0; i < kTickParts; ++i)
        if (pass_ns_[i] > 0)
            g_metrics.tick_slow_part_ns[i].fetch_add(static_cast<uint64_t>(pass_ns_[i]), std::memory_order_relaxed);
    if (now - start_ < kSpikeMs) return;
    if (spike_logged_ != Clock::time_point{} && now - spike_logged_ < kSpikeLogEvery) {
        ++spikes_unlogged_;
        return;
    }
    // The three parts it went to most.
    std::array<size_t, kTickParts> order{};
    for (size_t i = 0; i < kTickParts; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pass_ns_[a] > pass_ns_[b]; });
    std::string parts;
    for (size_t k = 0; k < 3 && pass_ns_[order[k]] > 0; ++k)
        parts += fmt::format("{}{} {:.0f} ms", parts.empty() ? "" : ", ", tick_part_name(static_cast<TickPart>(order[k])),
                             pass_ns_[order[k]] / 1e6);
    if (parts.empty()) parts = "no part timed";
    last_spike_ = fmt::format("a combat pass took {:.0f} ms: {}{}",
                              std::chrono::duration<double, std::milli>(now - start_).count(), parts,
                              spikes_unlogged_ ? fmt::format(" ({} more over {} ms since the last line)", spikes_unlogged_,
                                                             kSpikeMs.count())
                                               : std::string());
    spdlog::warn("[Tick] {}", last_spike_);
    spike_logged_ = now;
    spikes_unlogged_ = 0;
}

nlohmann::json ServerLoad::json(Clock::duration tick, const CreatureTiers& creatures) const {
    const auto spread = [](const TickProfile::Spread& s) {
        const auto r = [](double v) { return std::round(v * 1000.0) / 1000.0; };
        return nlohmann::json{{"p50", r(s.p50_ms)}, {"p95", r(s.p95_ms)}, {"max", r(s.max_ms)}, {"mean", r(s.mean_ms)}};
    };
    nlohmann::json out;
    const auto total = profile_.total();
    const double tick_ms = std::chrono::duration<double, std::milli>(tick).count();
    out["ticks"] = profile_.passes();
    out["tick_ms"] = tick_ms;
    out["tick"] = spread(total);
    nlohmann::json parts;
    for (size_t i = 0; i < kTickParts; ++i) {
        const auto part = static_cast<TickPart>(i);
        parts[tick_part_name(part)] = spread(profile_.part(part));
    }
    out["parts"] = std::move(parts);
    out["creatures"] = {{"total", creatures.total}, {"alive", creatures.alive}, {"dead", creatures.dead},
                        {"asleep", creatures.asleep()}, {"idle", creatures.idle}, {"combat", creatures.combat},
                        {"returning", creatures.returning}, {"walking", creatures.walking},
                        {"population", creatures.population}};
    // Over half the tick's own sleep in work, at the 95th pass.
    out["warning"] = total.p95_ms > tick_ms / 2
        ? nlohmann::json(fmt::format("p95 tick {:.1f} ms is over half the {:.0f} ms tick", total.p95_ms, tick_ms))
        : nlohmann::json(nullptr);
    return out;
}

}  // namespace aoc::metrics
