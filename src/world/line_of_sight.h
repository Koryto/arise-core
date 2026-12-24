#pragma once
// Whether one character sees another: retail's ABaseCharacter::IsWithinLineOfSight
// over the landscape's heights (world/terrain_heights.h) and the structures on it
// (world/structure_collision.h) -- docs/creature-ai.md, "Round 2: line of sight".
//
// Retail (SEEN, the CL439850 client; round 2's line-of-sight report):
//
//  * IsWithinLineOfSight(Other, bWorldOnly, bUseLOSCache) (protocol-ref) runs
//    one trace (protocol-ref) from the observer's eye -- its actor location,
//    the middle of its capsule, plus BaseEyeHeight 64 cm (APawn's constructor,
//    protocol-ref; no creature Blueprint overrides it, nor the player's pawn) --
//    to Other's actor location, the middle of its capsule.
//  * The channel is ECC_Visibility, or ECC_WorldStatic with bWorldOnly; simple
//    collision, both actors ignored. Pawns never block: both capsules ignore
//    Visibility.
//  * Blocked, it traces once more to the top of Other's capsule (its actor
//    location plus its capsule's half height) when Other is a pawn no farther
//    than 80 m from the eye, or has a capsule root no farther than 20 m
//    (protocol-ref, protocol-ref, squared).
//  * The answer is kept per observer, Other and channel, and used again while
//    it is younger than LineOfSightTimeTolerance, 2.0 s (`t + 2 > now`); the
//    rows are swept every LineOfSightCleanupTime, 30 s (EnableLOSCaching 1).
//
// Here a trace is blocked where the segment crosses the landscape's surface
// (`terrain_crosses`) or enters a structure's solid through a face that looks
// against it (`StructureCollision::segment`, which does not stop a segment
// leaving a solid it started in -- close to UE's simple trace, INFERRED).
// Which structures stop it (`StructureCollision::Filter`):
//
//   Visibility   every solid but a null navigation area and, with
//                `skip_blocking_volumes`, a BlockingVolume, whose InvisibleWall
//                profile ignores Visibility (INFERRED from the engine's
//                defaults);
//   WorldStatic  every solid but a null area.
//
// A harvestable tree or rock stops it whether harvested or not: the file does
// not know (`kGatherable`).
//
// The landscape: the segment is sampled every `terrain_step_cm`; a sample is
// above the surface where its z is at or over the ground there, under it
// where it is more than `terrain_tolerance_cm` below, and neither in between.
// Samples with no ground or neither side are skipped. Painted visibility holes
// split the segment into uninterrupted intact runs; sides never carry across a
// hole. A side change blocks unless that run's first and last classified samples
// are both under the surface -- a cave the heights file draws its landscape over
// (Kraken's Belly, 30 m down: cave to cave 1,639 of 1,639 pairs visible, cave to
// the surface over it 0 of 61; round 2's bench over the deployed files). A hole
// or a later both-under run never clears an earlier nonexempt obstruction.
//
// With neither file, everything is visible, as before. Pure: the server asks
// it (net/game_server/npc_sight.inl) and test_line_of_sight runs it on files
// of its own. Not safe from two threads at once while it reads the heights
// (TerrainHeights is not); the server asks under `client_mu_`.
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/terrain_holes.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>

namespace aoc::world {

/// The numbers a trace is made with: retail's, and this server's two for the
/// landscape (config/creature-ai.json `sight`).
struct LosOptions {
    double eye_height_cm = 64.0;        // APawn::BaseEyeHeight
    double pawn_retry_cm = 8000.0;      // the capsule-top retry, Other a pawn
    double capsule_retry_cm = 2000.0;   // the capsule-top retry, Other a capsule root
    double terrain_step_cm = 100.0;
    double terrain_tolerance_cm = 25.0;
    bool skip_blocking_volumes = true;  // Visibility passes BlockingVolumes
};

/// What stopped a trace.
enum class LosBlock : uint8_t { None, Terrain, Structure };

/// One answer and what each of its traces met.
struct LosResult {
    bool visible = true;
    LosBlock first = LosBlock::None;
    LosBlock second = LosBlock::None;   // the capsule-top retry, where it was traced
    bool retried = false;
    uint32_t mesh = 0;                  // the structure that stopped the last trace
};

/// What the asking has cost, for the log.
struct LosStats {
    uint64_t tests = 0;        // answers given
    uint64_t cached = 0;       // of them, out of the cache
    uint64_t blocked = 0;      // of them, not visible
    uint64_t traced = 0;       // LineOfSight::trace calls (each one or two traces)
    double trace_us = 0;       // their time, summed
    double max_trace_us = 0;
    void reset() { *this = LosStats{}; }
};

class LineOfSight {
public:
    /// Any pointer may be null or empty. None is owned: all outlive this.
    LineOfSight(const TerrainHeights* terrain, const StructureCollision* structures, LosOptions options = {},
                const TerrainHoles* holes = nullptr);

    bool has_terrain() const { return terrain_ && !terrain_->empty(); }
    bool has_holes() const { return holes_ && !holes_->empty(); }
    bool has_structures() const { return structures_ && !structures_->empty(); }
    /// Neither file: everything is visible.
    bool has_data() const { return has_terrain() || has_structures(); }
    const LosOptions& options() const { return options_; }

    /// Whether the observer, its capsule's middle at `observer_centre`, sees
    /// Other, the middle of its capsule at `other_centre` and its half height
    /// `other_half_height_cm`: retail's trace, with its retry to the top of
    /// Other's capsule (`other_is_pawn`: the 80 m limit, else 20 m), on the
    /// WorldStatic channel with `world_static_only`, else Visibility.
    LosResult trace(const double observer_centre[3], const double other_centre[3], double other_half_height_cm,
                    bool other_is_pawn, bool world_static_only) const;
    bool visible(const double observer_centre[3], const double other_centre[3], double other_half_height_cm,
                 bool other_is_pawn, bool world_static_only) const {
        return trace(observer_centre, other_centre, other_half_height_cm, other_is_pawn, world_static_only).visible;
    }

    /// Whether the segment from `a` to `b` crosses the landscape's surface
    /// (the file comment); false without heights.
    bool terrain_crosses(const double a[3], const double b[3]) const;

    /// The structures a trace on that channel stops at.
    StructureCollision::Filter filter(bool world_static_only) const;

private:
    LosBlock segment(const double a[3], const double b[3], StructureCollision::Filter filter, uint32_t& mesh) const;

    const TerrainHeights* terrain_;
    const StructureCollision* structures_;
    const TerrainHoles* holes_ = nullptr;
    LosOptions options_;
};

/// Retail's line-of-sight cache: an answer per observer, Other and channel,
/// used again while it is younger than the tolerance (`t + tolerance > now`),
/// traced again and kept otherwise.
class LosCache {
public:
    using Clock = std::chrono::steady_clock;
    struct Key {
        uint64_t observer = 0, other = 0;
        bool world_static_only = false;
        bool operator==(const Key& o) const {
            return observer == o.observer && other == o.other && world_static_only == o.world_static_only;
        }
    };

    /// The answer for `key` at `now`: the kept one while it is younger than
    /// `tolerance_s`, else `trace()`'s, kept with `now`. `stats` counts it.
    bool ask(const Key& key, Clock::time_point now, double tolerance_s, const std::function<bool()>& trace,
             LosStats* stats = nullptr);

    /// Drops every row no younger than `tolerance_s`: the sweep retail makes
    /// every LineOfSightCleanupTime. Returns how many it dropped.
    size_t sweep(Clock::time_point now, double tolerance_s);
    /// Drops every row `party` is in, either side: a creature gone.
    void forget(uint64_t party);
    size_t size() const { return rows_.size(); }
    void clear() { rows_.clear(); }

private:
    struct Hash {
        size_t operator()(const Key& k) const {
            uint64_t h = k.observer * 0x9E3779B97F4A7C15ull;
            h ^= (k.other + 0x7F4A7C159E3779B9ull + (h << 6) + (h >> 2));
            return static_cast<size_t>(h ^ (k.world_static_only ? 0x5bd1e995ull : 0));
        }
    };
    struct Row {
        Clock::time_point at{};
        bool visible = true;
    };
    std::unordered_map<Key, Row, Hash> rows_;
};

}  // namespace aoc::world
