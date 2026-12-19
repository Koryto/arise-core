// ============================================================================
//  tests/test_character_state_sync_gate.cpp
//
//  Unit tests for aoc::net::CharacterStateSyncGate (Perf/OOP Wave 8).
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "net/character/character_state_sync_gate.h"

#include <cassert>
#include <iostream>

using aoc::net::CharacterStateSyncGate;

int main() {
    CharacterStateSyncGate gate;
    assert(!gate.synced());

    CharacterStateSyncGate::Inputs base;
    base.char_id = "char-alpha";
    base.revision = 10;
    base.stat_array_key = 1;
    base.owner_info_exported = true;
    base.replication_ready = true;
    base.member_status_pending = false;

    // First pass always needs a snapshot.
    assert(gate.needs_snapshot(base));

    // Failed delivery keeps gate dirty so next upkeep retries.
    gate.record_sync(base, false);
    assert(!gate.synced());
    assert(gate.needs_snapshot(base));

    // Clean delivery settles gate; identical inputs skip snapshot.
    gate.record_sync(base, true);
    assert(gate.synced());
    assert(!gate.needs_snapshot(base));

    // Any character revision bump triggers a fresh snapshot.
    auto bumped = base;
    bumped.revision = 11;
    assert(gate.needs_snapshot(bumped));

    // Stat array key change (e.g., stats component export) triggers snapshot.
    auto stats_ready = base;
    stats_ready.stat_array_key = 2;
    assert(gate.needs_snapshot(stats_ready));

    // OwnerInfo export change triggers snapshot.
    auto owner_flipped = base;
    owner_flipped.owner_info_exported = false;
    assert(gate.needs_snapshot(owner_flipped));

    // Character swap on same connection triggers snapshot.
    auto swapped = base;
    swapped.char_id = "char-beta";
    assert(gate.needs_snapshot(swapped));

    // Replication not yet ready always needs a snapshot.
    auto not_ready = base;
    not_ready.replication_ready = false;
    assert(gate.needs_snapshot(not_ready));

    // Pending GM member status keeps snapshot enabled until sent/timed.
    auto gm_pending = base;
    gm_pending.member_status_pending = true;
    assert(gate.needs_snapshot(gm_pending));

    // Manual mark_dirty forces snapshot until next clean record_sync.
    gate.mark_dirty();
    assert(!gate.synced());
    assert(gate.needs_snapshot(base));
    gate.record_sync(base, true);
    assert(!gate.needs_snapshot(base));

    // Reset clears all cursor state.
    gate.reset();
    assert(!gate.synced());
    assert(gate.needs_snapshot(base));

    std::cout << "character state sync gate: all checks passed\n";
    return 0;
}
