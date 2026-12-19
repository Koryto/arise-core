#pragma once
// The operator's gather_band overrides (world.design_overrides, catalog `gather_band`, migration 193): one kind's band in a place --
// min, max, spread -- in place of the config's (config/gathering-tuning.json `dynamic_gathering`), docs/dev-settings.md "Design overrides".
//
// The other design overrides patch catalogs in place on the game thread. This one has no catalog: the reader is the gatherable spawn
// service's own worker thread (net/gathering/gatherable_spawns.h), which must never read the game's catalogs under `client_mu_`. So
// `DesignOverrides::apply` (game thread) publishes the whole set here when it differs from the one published before, and the worker
// reads a copy and compares the generation, which moves only when the content did. Process-wide like the live rate factors; in replay
// mode nothing publishes, the set stays empty and every band is the config's.
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "world/gathering/gathering_tuning.h"

namespace aoc::live_rates {

/// Kind (the spawner's name less _Large, _Medium or _Small, `DynamicGathering::kind_of`) -> the fields the operator set.
using GatherBands = std::map<std::string, aoc::world::DynamicGathering::BandOverride>;

namespace detail {
struct GatherBandBox {
    std::mutex mutex;
    GatherBands bands;
    std::atomic<uint64_t> generation{0};
};
inline GatherBandBox& gather_band_box() {
    static GatherBandBox instance;
    return instance;
}
}  // namespace detail

/// Replaces the published set; the generation moves only when it differs. Any thread.
inline void publish_gather_bands(GatherBands next) {
    auto& box = detail::gather_band_box();
    std::lock_guard<std::mutex> lock(box.mutex);
    if (next == box.bands) return;
    box.bands = std::move(next);
    box.generation.fetch_add(1, std::memory_order_release);
}

/// The generation now: 0 until something was published. A relaxed-cost read for a loop that only wants to know whether to look. Any thread.
inline uint64_t gather_bands_generation() { return detail::gather_band_box().generation.load(std::memory_order_acquire); }

/// A copy of the published set and its generation, taken together. Any thread.
inline std::pair<uint64_t, GatherBands> gather_bands() {
    auto& box = detail::gather_band_box();
    std::lock_guard<std::mutex> lock(box.mutex);
    return {box.generation.load(std::memory_order_relaxed), box.bands};
}

}  // namespace aoc::live_rates
