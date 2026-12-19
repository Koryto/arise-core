// ============================================================================
//  net/character/character_state_sync_gate.h
//
//  Per-connection change gate for `GameServer::replicate_character_state()`.
//
//  On a live server with ~150+ connected players, `connection_upkeep_locked()`
//  runs at ~5 Hz per connection. Previously every tick called
//  `character_states_.snapshot(client_key)`, deep-copying the full
//  `CharacterSnapshot` (equipment, inventory maps, wallet, reputation, known
//  recipes, effects, stats, identity strings) even when the character's
//  revision and delivery state had not changed since the previous pass.
//
//  `CharacterStateSyncGate` tracks the last cleanly delivered cursor
//  (character id, character revision, stat array key, owner-info export flag,
//  replication readiness, and retry flag). When none of those inputs have
//  changed and no previous send failed, callers can skip the expensive
//  `CharacterSnapshot` deep copy while still running lightweight non-snapshot
//  upkeep (PvP flag reconciliation, vitals throttle flush, node roles, etc.).
//
//  LAYER: net / character-lifecycle
// ============================================================================
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace aoc { namespace net {

/// Tracks whether a connection's character state requires a full
/// `CharacterSnapshot` copy and replication pass.
class CharacterStateSyncGate {
public:
    /// Lightweight inputs read without allocating a `CharacterSnapshot`.
    struct Inputs {
        std::string_view char_id{};
        uint64_t revision = 0;
        uint32_t stat_array_key = 0;
        bool owner_info_exported = false;
        bool replication_ready = false;
        bool member_status_pending = false;
    };

    /// Returns true if a full `CharacterSnapshot` pass is needed for `in`.
    bool needs_snapshot(const Inputs& in) const noexcept;

    /// Records the outcome of a full replication pass for `in`.
    /// When `all_delivered` is false, the gate stays dirty so the next upkeep
    /// pass retries any failed send.
    void record_sync(const Inputs& in, bool all_delivered);

    /// Forces the next call to `needs_snapshot()` to return true.
    void mark_dirty() noexcept { dirty_ = true; }

    /// Clears all state (e.g., on handshake / connection reset).
    void reset() noexcept;

    /// True if at least one pass completed cleanly and no retry is pending.
    bool synced() const noexcept { return synced_once_ && !dirty_; }

private:
    bool synced_once_ = false;
    bool dirty_ = false;
    std::string last_char_id_;
    uint64_t last_revision_ = 0;
    uint32_t last_stat_array_key_ = 0;
    bool last_owner_info_exported_ = false;
    bool last_replication_ready_ = false;
};

}}  // namespace aoc::net
