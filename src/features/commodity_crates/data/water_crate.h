#pragma once
// ============================================================================
//  features/commodity_crates/data/water_crate.h
//
//  Water-crate settle scheduling and pickup distance rules (#1972, #1977, #1982).
//
//  Observed wire behavior:
//    - UCrateMovementComponent::BeginPlay (protocol-ref) marks the component
//      locally settled (bLocallySettled @ +0x1E1 = true) and disables ticking.
//    - AAoCCargoActor::OnEnteredWaterVolume (protocol-ref) appends any newly
//      overlapped AWaterVolume to WaterVolumes (+0x4B8) and calls
//      UCrateMovementComponent::StartFalling (protocol-ref), which re-enables
//      ticking at Velocity.Z = -SinkSpeed (-150 cm/s, TickComponent protocol-ref).
//      Re-entering an already-tracked volume returns early without waking tick.
//    - UCrateMovementComponent::OnRep_CrateState (protocol-ref) teleports the
//      actor to CrateState.Location/Rotation, sets bLocallySettled = bSettled,
//      and calls SetComponentTickEnabled(false) when bSettled is true.
//      GetLifetimeReplicatedProps (protocol-ref) registers CrateState as
//      REPNOTIFY_OnChanged.
//
//  Sending FCrateState in the same tick as the actor open loses the race to
//  OnEnteredWaterVolume on the next client physics overlap pass, so water
//  crates visually sink to the seabed while the server keeps their surface
//  spawn coordinates and refuses pickup with TooFar. Delaying the first settle
//  past OnEnteredWaterVolume and confirming once with a 1 cm quantized Z delta
//  keeps water crates settled on the surface; water-column reach bounds ensure
//  a client hitch that sinks a crate vertically never triggers false TooFar.
// ============================================================================
#include "world/dropped_crates.h"
#include "world/water_volumes.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::commodity_crates {

/// Pure policy for classifying crates over water, scheduling CrateMovement's
/// FCrateState updates, and computing pickup/break-open reach.
class WaterCratePolicy {
public:
    /// Water surface up to this far below spawn_z still classifies as water
    /// (covers ocean wave / boat-deck drop offsets above WaterPPV_C top while
    /// excluding high docks and bridges).
    static constexpr double kWaterBelowSpawnCm = 250.0;
    /// Water surface any distance above spawn_z classifies as water.
    static constexpr double kWaterAboveSpawnCm = 100000.0;
    /// A solid structure floor (dock, bridge) within this band of spawn_z and
    /// at or above the water surface (less margin) keeps the crate on dry
    /// structure rules instead of water rules.
    static constexpr double kStructureFloorBandCm = 150.0;
    static constexpr double kStructureAboveWaterMarginCm = 50.0;
    /// First FCrateState settle delay after open completes for a water crate
    /// (retail Lance drop sent FCrateState at +130 ms, CoA at +66 ms).
    static constexpr std::chrono::milliseconds kSettleDelay{250};
    /// Second confirmation FCrateState delay after open completes, catching
    /// slow client overlap ticks or async CargoMesh loads.
    static constexpr std::chrono::milliseconds kConfirmDelay{1500};
    /// Quantized Z offset (1 cm, FVector_NetQuantize whole-cm grid) applied on
    /// stage 1 so stage 2's canonical Z always triggers REPNOTIFY_OnChanged.
    static constexpr double kStage1ZOffsetCm = 1.0;
    /// Fallback vertical sink depth below spawn_z when terrain heights have no
    /// tile under deep open ocean.
    static constexpr double kFallbackMaxDepthCm = 5000.0;
    /// Final stage index once all scheduled FCrateState updates have been sent.
    static constexpr uint8_t kStageComplete = 2;

    /// One scheduled FCrateState transmission.
    struct PendingState {
        std::array<double, 3> location{};
        double yaw_deg = 0.0;
        uint8_t next_stage = kStageComplete;
    };

    /// Returns true when a crate at `spawn` lies in or directly over open water
    /// (covered by a swim/sea volume with ground below the surface, and not
    /// resting on a dock or bridge structure floor above the water surface).
    static bool is_in_water(const std::array<double, 3>& spawn, const aoc::world::WaterVolumes& water,
                            std::optional<double> terrain_ground_z, const std::vector<double>& structure_floors);

    /// Returns the next FCrateState update due for an opened crate view, or
    /// nullopt if nothing is due yet or all stages are complete.
    /// Non-water crates emit canonical `landing.rest` immediately (stage 0 -> 2).
    /// Water crates emit `landing.rest + (0, 0, +1 cm)` at `kSettleDelay`
    /// (stage 0 -> 1) and canonical `landing.rest` at `kConfirmDelay` (stage 1 -> 2).
    static std::optional<PendingState> next_settle_state(const aoc::world::CrateLanding& landing, bool in_water,
                                                         uint8_t state_stage,
                                                         std::chrono::steady_clock::duration since_open);

    /// Effective distance in cm from `player` to a crate at `crate_spawn`.
    /// For non-water crates, or when `player` is at or above `crate_spawn[2]`,
    /// returns 3D Euclidean distance. For water crates when `player` is below
    /// `crate_spawn[2]`, measures distance to the vertical water column
    /// `[min_z, crate_spawn[2]]` (keeping horizontal distance exact).
    static double pickup_distance_cm(const std::array<double, 3>& player, const std::array<double, 3>& crate_spawn,
                                     bool in_water, std::optional<double> seabed_z);
};

}  // namespace aoc::commodity_crates
