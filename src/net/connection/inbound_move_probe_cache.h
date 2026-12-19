#pragma once
// Revision-keyed movement probe cache for `GameServer::handle_game_data` and
// `GameServer::move_terms` (`TickPart::Inbound`, ~5,500-6,000 packets/sec).
//
// Without caching, every inbound datagram acquires `WorldState::mutex_` to scan
// all 15-30 `StatusEffect` entries in `locks_movement(...)` and heap-copies
// `character.identity().name`, then `judge_movement` -> `move_terms` acquires
// `WorldState::mutex_` a second time to read `gm_no_clip`, `gm_speed`, and
// `move_speed_mult` (~11,000+ locks/sec and ~150k+ catalog lookups/sec).
//
// `InboundMoveProbeCache` caches the movement-lock verdict, character name, and
// per-packet movement terms keyed by `character.revision()` and the earliest
// active movement-lock expiry timestamp. When unrooted/unstunned (99.9% of
// moves), `locks_movement == false` remains valid until `character.revision()`
// changes. When rooted/stunned, it stays valid until either `revision` changes
// or `now >= lock_valid_until`, ensuring zero-latency release on lock expiry.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::net {

/// Caches movement-lock and move-terms probes across inbound packets for one connection.
class InboundMoveProbeCache final {
public:
    using Clock = std::chrono::steady_clock;

    /// Movement-judge seat terms captured in the same `WorldState::read` as the
    /// walk-hold probe so `move_terms` avoids a redundant second lock.
    struct MoveTermsSeat {
        bool gm_free = false;
        float move_speed_mult = 1.0f;
    };

    /// Returns true if the cached `(hold_walks, hold_rotation, name)` result is
    /// still valid for `(revision, now)` and lock probes can be skipped.
    bool lock_cache_hit(uint64_t revision, Clock::time_point now) const noexcept;

    /// Records the refreshed movement and rotation lock probe for `revision`.
    /// When neither lock is active, pass `Clock::time_point::max()` as
    /// `valid_until` because an unlocked effect list cannot spontaneously lock
    /// without bumping `revision`. When either lock is active, pass the earliest
    /// active effect expiry so release is detected on the exact tick
    /// `now >= valid_until`.
    void store_lock_probe(uint64_t revision,
                          bool movement_locked,
                          Clock::time_point valid_until,
                          std::string character_name,
                          bool rotation_locked = false);

    /// Cached movement-lock verdict from the last valid probe.
    bool cached_movement_locked() const noexcept { return movement_locked_; }

    /// Cached rotation-lock verdict from the last valid probe.
    bool cached_rotation_locked() const noexcept { return rotation_locked_; }

    /// Cached character display name (updated only on `revision` change).
    const std::string& cached_name() const noexcept { return name_; }

    /// Scopes the current packet's `(gm_free, move_speed_mult)` so `move_terms`
    /// reads them without a second `WorldState` lock, while direct test calls to
    /// `judge_movement` outside `handle_game_data` fall back to live reads.
    void set_packet_terms(MoveTermsSeat seat) noexcept { packet_terms_ = seat; }
    void clear_packet_terms() noexcept { packet_terms_.reset(); }
    const std::optional<MoveTermsSeat>& packet_terms() const noexcept { return packet_terms_; }

    /// Clears all cached state (e.g., on connection reset).
    void reset() noexcept {
        has_lock_probe_ = false;
        revision_ = 0;
        movement_locked_ = false;
        rotation_locked_ = false;
        lock_valid_until_ = {};
        name_.clear();
        packet_terms_.reset();
    }

private:
    bool has_lock_probe_ = false;
    uint64_t revision_ = 0;
    bool movement_locked_ = false;
    bool rotation_locked_ = false;
    Clock::time_point lock_valid_until_{};
    std::string name_;
    std::optional<MoveTermsSeat> packet_terms_;
};

}  // namespace aoc::net
