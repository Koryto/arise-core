#pragma once
// Dirty-state gate for `GameServer::close_finished_zones` and
// `GameServer::erupt_shown_zones` (`TickPart::Abilities`, 62.5 Hz combat loop).
//
// Whenever at least one client has a lingering zone shown on screen, the naive
// 62.5 Hz passes lock `zone_actor_mu_`, allocate heap `std::set`s of standing
// instances and pending bubbles, and scan every client's `lingering_shown` map
// even on ticks where no zone expired, opened, or needs eruption.
//
// `ZoneVisibilityTracker` validates the observed `(standing_revision,
// total_shown_entries, total_erupted_entries)` counters so quiet ticks skip
// mutex locks and allocations in O(1), while remaining automatically safe even
// if external code or tests directly mutate a client's `lingering_shown` map.

#include <cstddef>
#include <cstdint>

namespace aoc::combat {

/// Tracks whether the lingering-zone close and eruption passes have pending work.
class ZoneVisibilityTracker final {
public:
    /// Returns true when `close_finished_zones` must inspect standing zones and
    /// queued bubble opens to close retired channels.
    bool needs_close_pass(uint64_t standing_revision, size_t total_shown_entries) const noexcept;

    /// Records the result of a completed `close_finished_zones` sweep.
    /// If `had_deferred_bubbles` is true (a retired bubble still had an in-flight
    /// open), the next tick will re-run until the bubble finishes opening.
    void record_close_pass(uint64_t standing_revision,
                           size_t remaining_shown_entries,
                           bool had_deferred_bubbles) noexcept;

    /// Returns true when `erupt_shown_zones` must scan clients for newly opened
    /// non-delayed zones awaiting their activation FX packet.
    bool needs_erupt_pass(uint64_t standing_revision,
                          size_t total_shown_entries,
                          size_t total_erupted_entries) const noexcept;

    /// Records the result of a completed `erupt_shown_zones` sweep.
    /// If `any_pending_retry` is true (a non-delayed zone's reliable send was
    /// deferred because its channel open had not yet drained), the next tick
    /// will retry.
    void record_erupt_pass(uint64_t standing_revision,
                           size_t total_shown_entries,
                           size_t total_erupted_entries,
                           bool any_pending_retry) noexcept;

    /// Clears all cached pass state (for example on server reset).
    void reset() noexcept;

private:
    bool close_clean_ = false;
    uint64_t close_revision_ = 0;
    size_t close_shown_entries_ = 0;

    bool erupt_clean_ = false;
    uint64_t erupt_revision_ = 0;
    size_t erupt_shown_entries_ = 0;
    size_t erupt_erupted_entries_ = 0;
};

}  // namespace aoc::combat
