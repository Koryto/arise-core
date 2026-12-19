#pragma once

#include "features/combat/data/native_hit_event.h"
#include "features/combat/net/prepared_hit.h"

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::net {

struct PreparedHitTarget {
    combat::NativeHitTarget requested;
    // Redirects and misses have no original nonstat payload.
    std::optional<PreparedHitPayload> payload;
    // Position in the admitted ORIGINAL array, also retained on its share.
    size_t original_index = 0;
};

struct PreparedHitRedirects {
    float retained_ratio = 1;
    // Native current selection admits at most one strongest protector.
    std::vector<PreparedHitTarget> shares;
};

struct CommittedHitTarget {
    // Commit may add actual Lethal; already prepared roll/Redirect flags
    // remain set. This callback never rerolls or turns a priced hit Miss.
    uint8_t flags = 0;
    std::vector<std::pair<uint64_t, float>> effective_stat_mods;
};

// Every preparation method is read-only against the world. It may read only
// the source frozen by freeze_source and recipient state before ANY commit.
// A missing price/payload returns nullopt. Commit methods consume those
// already prepared values; they must not reprice or reroll. Native delivery
// rechecks admission separately immediately before each target applies.
// This component supplies ordering, not a parser or rollback mechanism.
class IHitTransactionSink {
public:
    virtual ~IHitTransactionSink() = default;
    virtual bool freeze_source(const combat::NativeHitEvent& admitted) = 0;
    virtual std::optional<PreparedHitTarget> prepare_original(
        size_t index, const combat::NativeHitEvent& admitted) = 0;
    virtual std::optional<PreparedHitRedirects> prepare_redirects(
        size_t index, const std::vector<PreparedHitTarget>& originals) = 0;

    // Called for EVERY prepared row, including Miss/null-component rows,
    // after earlier accepted targets may have changed life/effects. The
    // actual record's null-target policy, types/life/requirements decide.
    // False drops this row from both final raw targets and child dispatch.
    virtual bool admit_application(const PreparedHitTarget& target) = 0;
    // Called for EVERY accepted row, before it enters the final array.
    // Native per-target order is stats -> incoming -> prepared nonstat
    // payload -> Spawn/FireProjectiles. Miss/null rows skip stat/nonstat
    // application, but still reach the per-target Spawn/Fire phase. Requested
    // stat mods are already float-scaled; never reprice or reroll here.
    // Return only effective values of actual applied mods and added flags;
    // the framework preserves every already prepared flag, including Miss.
    virtual CommittedHitTarget commit(const PreparedHitTarget& target) = 0;
    // Captured only after every row committed. Nullopt means unavailable,
    // rather than a fabricated view of the original or the protector.
    virtual std::optional<world::EffectTargetView> live_view(uint64_t actor) = 0;
    virtual void owner_hits(const combat::NativeHitEvent& hit) = 0;
    virtual void hit_reactions(const combat::NativeHitEvent& hit) = 0;
    // ONLY RecursiveHit dispatch, once after both complete-hit hooks.
    // Per-target Spawn/FireProjectiles belongs inside commit above.
    // The adapter retains native recursive-target eligibility.
    virtual void dispatch_recursive_hits(const std::vector<PreparedHitTarget>& rows,
                                   const combat::NativeHitEvent& hit) = 0;
};

class HitTransaction {
public:
    // One actual, caller-owned FHitInst. Empty/unknown/invalid preparation
    // returns nullopt before any commit or reaction. Known admitted Misses
    // bypass preparation/stat application, but still require admission and
    // the per-target commit phase. Accepted Misses remain raw targets and
    // later RecursiveHit dispatch. If all
    // rows drop, return a known empty hit after the full-hit hooks; this is
    // not an unknown preparation failure. A zero-retained original is removed after
    // share preparation, before commits, as native does at146119099.
    static std::optional<combat::NativeHitEvent> apply(
        const combat::NativeHitEvent& admitted, IHitTransactionSink& sink);
};

} // namespace aoc::net
