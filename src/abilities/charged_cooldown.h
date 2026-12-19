#pragma once
// What a charge-based ability owes, as retail keeps it (docs/cooldown-clock.md):
// one entry per ability, `started` anchored at the first use and never
// moved, `ends` the moment the *next* charge returns, and a delta sent for
// every refill until the pool is full -- then the entry is removed
// (`GameServer::replicate_cooldown`, `refill_cooldown`).
//
// A single-charge ability is the same rule with a maximum of one. The entry
// is made by the use that spends from it, so a new entry's `maximum` is 0,
// not 1: `spend` sizes the pool on it. Defaulted to 1, a single-charge
// ability's new entry already matched its ceiling, was never filled, and
// its one charge was never counted spent -- "ready after 12.0s measured
// (expected 0.0s)" for 864 of the 893 cooldown records (review of MR !39).
#include <cstdint>

namespace aoc::abilities {

struct ChargedCooldown {
    int32_t remaining = 0;      // what is left to spend
    int32_t maximum = 0;        // 0 until the first use sizes the pool
    float seconds = 0.0f;       // what one charge costs to get back
    double window_start = 0.0;  // the anchor; 0 while no window runs
    double refill_at = 0.0;     // when the next charge returns
    double due_at = 0.0;        // a use whose cast has not finished yet
    int32_t spent = 0;          // charges spent since the pool was last full

    /// One use taken from a pool of `ceiling` charges. A pool this character
    /// has not spent from yet, or whose size changed, is full first; a use
    /// with nothing left counts nothing.
    void spend(int32_t ceiling);

    /// Whether a window's clock is running: one was opened and is not full,
    /// and no use's cast is still pending (`due_at`). What `shift` can move.
    bool running() const { return window_start != 0.0 && due_at <= 0.0 && remaining < maximum; }

    /// The running window's clock moved by `delta` seconds at `now`: a hit's
    /// `ModifyCooldownsIds` (abilities/effect_record_catalog.h,
    /// `ModifyCooldown`). `refill_at` moves and the anchor does not -- retail's
    /// own Hex entry that Perfect Timing's -5 met at the cast went out as
    /// start = the cast, end = start + 15 of a 20 s `InitialCooldown`
    /// (aoc_summoner_ability_rotation_20260218_140035.pcap, 3.828 s). Returns
    /// how many charges are back by `now` on the moved clock, each a refill
    /// the caller still has to make (`GameServer::refill_cooldown`, which
    /// takes the entry out once the pool is full: retail removed Hex's item
    /// in the packet of every detonation, the same capture). A pool with no
    /// window running -- full, or a use whose cast has not finished
    /// (`due_at`) -- has no clock to move: nothing moves and none are back.
    int32_t shift(double delta, double now);
};

}  // namespace aoc::abilities
