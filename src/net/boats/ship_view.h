#pragma once

// Other players' views of a boat that is out (docs/boats.md section 4.12).
//
// INFERRED: every Corsair capture is from the owner's side, so how retail
// shows a ship to a second client is not on record. Gregory chose on
// 2026-10-24 to build it from the caravan observer path
// (features/caravans/net/caravan_views.h, "L__Wagon_Created_by_Other_Player")
// on the population channels the Cleric's pets use
// (features/combat/net/pet_actor_view.h): one receipt per viewer and launch,
// opened with the owner's own ShipOpen payload, moved with movement updates
// (reliable, on the pets' send_on_mount_channel), told who is at the helm with
// the ship's RiderPtr, shown the Corsair's fish tanks and radar on channels of
// their own, and closed with a kept close when the boat goes, its owner leaves
// the viewer's world, or it sails out of range. A player who arrives after the
// ship rose is opened at its current place with its current helmsman, the
// caravan views' late-join rule.

#include "features/players/net/move_stream.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::net {

/// One of a ship's attachments as its owner's open built it: a Corsair fish tank
/// (BP_FishHoldingTankBase), the Corsair radar (BP_RadarStation), or a Caravel
/// potion launcher (BP_PotionLauncherBase) -- an actor of its own, attached to
/// the ship's mesh at the "Hull" socket (docs/boats.md 4.4, 4.16,
/// GameServer::open_boat_attachments). Its payload names only the ship, the
/// mesh and its own parts, so it is the same on every connection.
struct ShipObserverPart {
    protocol::emit::FIntrepidNetworkGUID actor{};
    protocol::emit::BunchWriter payload;
    size_t split = 0;
    // The ship's port pointed at it (ShipOpenCodec::child_actor, h18): a block
    // on the SHIP's channel, sent once the part's own open went out.
    protocol::emit::BunchWriter port;
    // The attachment InteractableComponent zone for observer ic_maps: 0 for fish tanks, 2 for weapon stations.
    uint16_t interact_zone = 0;
};

/// What the owner's open of its ship was built from, kept for the viewers:
/// the class payload and its export split (NpcEmitter::build_class_payload),
/// the bunches of the ship's other parts (`ship_extras_payloads`: its body and
/// the Corsair's deck), and the opens of its fish tanks and radar. The place
/// the payload names is where it rose; a viewer is moved on from there with
/// its first movement update.
struct ShipObserverOpen {
    protocol::emit::BunchWriter payload;
    size_t split = 0;
    // The StatRepInt32EveryoneProxy key the open writes and the Health its row 17 holds (net/boats/ship_open.h `everyone_stats`):
    // where a view's own chain of the hull's Health starts (ShipView::stat_key, docs/boats.md 4.15).
    uint32_t stat_key = 0;
    float health = 0;
    std::vector<protocol::emit::BunchWriter> extras;
    std::vector<ShipObserverPart> attachments;
};

/// One connection's receipt for a fish tank or the radar of another player's
/// ship: its own population channel, opened after the ship's parts went.
struct ShipPartView : PopulationDelivery {
    uint64_t actor = 0;
    bool port_sent = false;   // the ship's port pointed at it on this connection
};

/// One connection's receipt for another player's boat.
struct ShipView : PopulationDelivery {
    protocol::emit::FIntrepidNetworkGUID actor{};
    uint64_t launch = 0;      // the boat's launch (ActiveBoat::block_base): a new launch is a new view
    bool retiring = false;
    bool extras_sent = false;
    uint64_t extras_checkpoint = 0; // reliable_resend checkpoint when extras (CharacterMesh0) were sent on ship channel
    // The helmsman this viewer was told of (the rider's body on this
    // connection, 0: nobody); unset until the first telling.
    std::optional<uint64_t> rider_sent;
    // x, y, z, yaw last sent.
    std::optional<std::array<double, 4>> movement_sent;
    // The relay's handle 67 as this viewer was told it, and how many more updates repeat it (CaravanService's
    // relay_input); and whether an unreliable update went since the last reliable one at rest, which the heartbeat then
    // owes once the relay is idle (`sync_ship_views`): a lost stop does not leave the ship gliding on.
    uint8_t relay_input = 0;
    uint8_t relay_input_owed = 0;
    bool settle_owed = false;
    // The hull's Health on this connection (docs/boats.md 4.15): its StatRepInt32EveryoneProxy key, a chain of its own (the open's
    // key, then one a delta), and the Health it was last told. A client holds one chain an array: the owner's is ActiveBoat's.
    uint32_t stat_key = 0;
    float health_sent = 0;
    // Its fish tanks and radar as this connection holds them, in the order
    // they were begun; closed before the ship.
    std::vector<ShipPartView> parts;

    /// Opened, not on its way out, and still the same launch.
    bool known(uint64_t current_launch) const;
};

/// The attachments of `open` (their indices) that `view` has not begun to
/// open, in `open`'s order: none until the ship's own parts went
/// (`extras_sent`) -- a tank and the radar hang on the ship's mesh, which the
/// body bunch names -- and none for a view that is not `known` any more.
std::vector<size_t> ship_parts_owed(const ShipView& view, const ShipObserverOpen& open, uint64_t current_launch);

/// One interactable of a ship whose two state maps (InteractVisibleStateMap and InteractGameplayStateMap:
/// `ShipOpenCodec::ic_maps`, fields 9 and 10) a viewer is sent an entry of under its OWN CharacterGuid.
struct ShipViewerMap {
    uint64_t part = 0;      // the component: a ShipLayout offset from the ship's actor
    uint16_t input = 0;     // the maps' key
    bool visible = false;   // the viewer's entry in the visible map
    bool usable = false;    // and in the gameplay map
    bool operator==(const ShipViewerMap&) const = default;
};

/// The interactables of a ship a viewer needs an entry of its own for, in the order they are sent. The client reads
/// both maps for the local player's CharacterGuid (docs/boats.md 4.12 "The open" and 4.14, 11;
/// docs/plot-actors.md:342-351), and the owner's entries (`GameServer::send_boat_maps`) are under the owner's.
/// `helm_open`: a player who is not the owner may take the helm (`ActiveBoat::helm_open_to_guests`). The entry is the
/// owner's own (the rider zone, not visible, usable: deploy_ship_ic_maps_pkt2841), INFERRED for a guest. SEEN on two
/// clients 2026-11-27: the owner, sent it, had the helm as their focus; a guest, sent none, had no focus at all
/// beside the same Rowboat.
/// `climb_parts`: the Corsair's ramps and ladder are out (`ship_extra_components`).
std::vector<ShipViewerMap> ship_viewer_maps(bool helm_open, bool climb_parts);

/// Caravel side-ladder interactables owed to viewers when `ship_extra_components` is on (BP_CaravelBase).
std::vector<ShipViewerMap> ship_caravel_climb_maps();

/// True when a boat is a Caravel (template 0x5429e7d05cb10002 or BP_NodeCaravel / BP_CaravelBase class path).
inline bool is_caravel_vessel(uint64_t record, std::string_view class_path = {}) {
    return record == 0x5429e7d05cb10002ULL || class_path.find("Caravel") != std::string_view::npos;
}

/// Whether a boat at `boat` is in range of a viewer at `viewer` (a negative
/// radius counts as 0).
bool ship_in_view(const std::array<double, 3>& viewer, const std::array<double, 3>& boat, double radius_cm);

/// How much further than the open radius a ship a viewer already holds stays
/// shown: RemotePlayers keeps the owner's body to the population's close
/// radius, the open radius x 1.25 (world::MonsterPopulation::kCloseRadiusScale;
/// ship_views.inl asserts the two are one number). Closed at the open radius
/// instead, the ship went while its helmsman's body stayed: unseated where the
/// ship was last shown and, with no move of its own at the helm, standing there.
inline constexpr double kShipKeepRadiusScale = 1.25;

/// The radius a viewer is shown a ship within: `radius_cm` to open one,
/// `radius_cm` x kShipKeepRadiusScale to keep one it holds (`held`), unless
/// `hysteresis` is off (AOC_SHIP_VIEW_KEEP_RADIUS_OFF=1: the open radius for
/// both, as before). A negative radius counts as 0.
double ship_view_radius(double radius_cm, bool held, bool hysteresis = true);

/// Whether the viewer is owed a movement update: never told, moved at least
/// `min_move_cm`, or turned at least `min_turn_deg`.
/// The 5 cm and 1 degree defaults are our own send thresholds (docs/boats.md
/// 4.12 gives none), not a retail value: nothing in docs/ or the protocol notes
/// names a ReplicatedMovement threshold for a ship.
bool ship_movement_owed(const std::optional<std::array<double, 4>>& sent, const std::array<double, 3>& where,
                        double yaw, double min_move_cm = 5.0, double min_turn_deg = 1.0);

/// What a pass owes the helm of a ship on one connection: the rider to show (0: take the one shown off), and whether the
/// ship's RiderPtr is left as it is -- a body is still taken off its seat, but the ship is not told it has no rider.
struct ShipRiderStep {
    uint64_t rider = 0;
    bool keep_ship_rider = false;
};

/// The helm's step for a connection that was told `sent` (0: nobody; unset: nothing yet) when `rider_now` is the body it
/// should be shown seated, or nothing when nothing is owed (docs/boats.md 4.12, 4.14).
/// `own_seat`: the connection is itself at the helm -- the guest sailing the boat (its view of the ship), or the boat's
/// owner at their own helm. The ship's RiderPtr there is that connection's own pawn (`board_boat`), which no step may
/// clear, and nothing is shown seated beside it; but a body it was shown seated BEFORE it sat (the owner who just got off,
/// a guest the owner's client still shows at the helm) is still taken off its seat, or it stays seated and frozen for the
/// whole ride.
std::optional<ShipRiderStep> ship_rider_step(const std::optional<uint64_t>& sent, uint64_t rider_now, bool own_seat);

// ---- The ship's movement to its viewers (docs/boats.md 4.12 "Movement") ----

/// How often the ship's movement goes to its viewers while its helmsman's
/// moves arrive, ms: a driven wagon's (CaravanService::kRelayStepMs), retail's
/// 67 ms median for a wagon's observers (docs/caravans-driving.md 6.5). SEEN
/// for the wagon, INFERRED for a ship: no capture holds a second client's ship.
inline constexpr int kShipRelayStepMs = 67;
/// How long a ship told it moves goes without a new move before it is told it
/// stopped, and how long after its last moving update the relay counts as
/// active, ms: RemotePlayers::kStall and MoveStream::kStaleSeconds' 250.
inline constexpr int kShipRelayIdleMs = 250;

/// One ship's relay (ActiveBoat::relay): the last of its moves relayed, when
/// the next step is due, whether the last update said it moves and when one
/// last did, and the place and yaw last relayed.
struct ShipRelayState {
    uint64_t relayed_seq = 0;
    std::chrono::steady_clock::time_point next_relay{};
    std::chrono::steady_clock::time_point fresh_at{};    // the step that took the newest move
    std::chrono::steady_clock::time_point moved_at{};    // the last update that said it moves
    bool relay_moving = false;
    std::optional<std::array<double, 4>> relayed;        // x, y, z, yaw
};

/// What one relay step tells every viewer: where the ship is and faces, its
/// velocity, the helmsman's move clock (handle 31) and input bits (67).
struct ShipRelayUpdate {
    std::array<double, 3> location{};
    double yaw = 0;
    std::array<double, 3> velocity{};
    double clock = 0;
    uint8_t input = 0;
};

/// The update owed at `now`, or nothing: one per kShipRelayStepMs step while
/// new moves arrive, at the stream's own velocity (MoveStream::
/// current_velocity) and clock; a new move that leaves it at rest where it
/// was, facing the same way, says nothing; and once the moves stop for
/// kShipRelayIdleMs, one update at rest. Nothing when nothing is new.
std::optional<ShipRelayUpdate> ship_relay_step(const aoc::players::MoveStream& moves, double yaw, ShipRelayState& relay,
                                               std::chrono::steady_clock::time_point now);

/// Whether the relay is carrying the ship (it moves, or did within
/// kShipRelayIdleMs): the heartbeat's reliable update waits meanwhile.
bool ship_relay_active(const ShipRelayState& relay, std::chrono::steady_clock::time_point now);

// ---- On the deck (docs/boats.md 4.12 "On the deck") ----

/// How far a ship's mesh hangs under its root, cm. SEEN for the
/// CollisionCylinder: BP_NavalVehicleBase's cooked export puts it at relative
/// Z -502.10852 under the WaterShapeComponent, the root. INFERRED for
/// CharacterMesh0, which hangs on the cylinder with no transform of its own in
/// BP_NavalVehicleBase or BP_CorsairBase; retail's Corsair deck sample
/// (940.7, -153.6, 441.0) sits inside the hull's box from there. Not the
/// Rowboat's mesh: its separately exported hierarchy gives 63.75 cm below the root.
inline constexpr double kShipMeshBelowRootCm = 502.10852;
// BP_CaravelBase overrides CollisionCylinder RelativeLocation to (99.59579, 0.0, -196.078) under WaterShapeComponent;
// CharacterMesh0 (SK_Caravel) hangs directly on CollisionCylinder with identity transform (BP_CaravelBase.uasset).
inline constexpr double kCaravelMeshForwardCm = 99.59579;
inline constexpr double kCaravelMeshBelowRootCm = 196.078;
// BP_RowBoatBase: root Z scale .75, cylinder Z -10, mesh Z -75 with absolute scale (docs/boats.md 4.12).
inline constexpr double kRowboatCylinderBelowRootCm = 7.5;
inline constexpr double kRowboatMeshBelowRootCm = 63.75;

/// Settled waterline height of a floating Rowboat's root above the water surface, cm (#1975).
/// BP_RowBoatBase WaterShapeComponent BoxExtent.Z = 96.0 * RelativeScale3D.Z = 0.75 -> 72.0 cm scaled half-height,
/// resting at 80% above waterline (57.6 cm; keel at -63.75 + 57.6 = -6.15 cm in water). Verified live on driven
/// Rowboats in both ocean (3857.55 - 3800.0 = 57.55 cm) and Joeva's lake (10560.35 - 10502.75 = 57.60 cm).
inline constexpr double kRowboatWaterlineOffsetCm = 57.6;

/// Standing deck height on a Rowboat's CharacterMesh0, cm (live sample (-0.8, 0, 113.0) in vehicle_rules.h; owner_pet_deck).
inline constexpr double kRowboatDeckStandZCm = 113.0;

/// Computes the settled world Z of a deployed Rowboat from its deploy target Z and optional water volume surface Z (#1975).
/// Spawning at the settled waterline avoids leaving undriven Rowboats floating 38.4 cm above the water (retail's +96 cm
/// MOVE_Falling drop height is never simulated server-side).
double rowboat_waterline_z(double deploy_z, std::optional<double> water_surface_z);

/// Vessel hull class for clamping a mount summoned onto a deck (`summon_deck`, #1975).
enum class DeckSummonKind {
    Rowboat,
    Ship,
    Caravan,
};

/// Transforms a world summon offset `(step_x, step_y)` onto a vessel deck and clamps it strictly inside that vessel's
/// walkable hull footprint so summoned mounts and crate mules never spawn floating in mid-air metres away from the boat (#1975).
/// On a Rowboat, Z is also anchored to the deck floor height so standing on the gunwale or jumping does not elevate the mount.
std::array<double, 3> clamp_deck_summon_offset(const std::array<double, 3>& on_relative, double step_x, double step_y,
                                               double deck_yaw_deg, DeckSummonKind kind, bool on_mesh = true);

/// How far a caravan or raft's `CharacterMesh0` hangs under its root (`CollisionCylinder`), cm.
/// SEEN in cooked `Caravan_Base.json` (`CharacterMesh0.RelativeLocation.Z = -96.0`, `TrailerMesh` = 0.0).
inline constexpr double kCaravanMeshBelowRootCm = 96.0;

/// Where on the ship `base` names, if it is one of its parts: the offset
/// from the ship's actor GUID, within ShipLayout::kSpan and with the actor's
/// own server id and randomizer (ship_layout.h mints every part so).
std::optional<uint64_t> ship_part_of(const protocol::emit::FIntrepidNetworkGUID& ship, uint64_t base_object,
                                     uint32_t base_server, uint32_t base_randomizer);

/// Corsair climb components and their cooked mesh-relative poses; interaction points are relative to the actor root.
/// BP_CorsairBase and ICD_Corsair_* rows, docs/boats.md "Corsair climbing".
struct ShipClimb {
    uint64_t interactable_part;
    uint64_t spline_part;
    std::array<double, 3> spline_origin;
    double pitch_deg;
    double yaw_deg;
    std::array<double, 3> interaction_point;
    double radius_cm;
};

const ShipClimb* ship_climb_by_interactable(uint64_t part);
const ShipClimb* ship_climb_by_base(uint64_t part);

/// Distance below the root for an exported movement base: the mesh is 502.10852 cm
/// below a Corsair root, 196.078 cm below a Caravel root, or 63.75 cm below a Rowboat root;
/// WaterShapeComponent is at the root.
double deck_base_below_root_cm(uint64_t part, bool rowboat, bool caravel = false);

/// Resolve inline default subobjects to exported primitive components; ship climb bases retain their exported spline identity.
bool normalize_ship_deck_base(const protocol::emit::FIntrepidNetworkGUID& ship, bool rowboat,
                               aoc::wire::PackedCharacterMove& move, bool caravel = false);

/// The world point for an exported deck or climb base, using its cooked rotation and origin without scaling the reported point.
std::array<double, 3> ship_deck_world_point(const std::array<double, 3>& where, double yaw_deg,
                                            const std::array<double, 3>& relative, uint64_t part, bool rowboat,
                                            bool caravel = false);

/// The world place of `relative`, a based move's location on a ship at
/// `where` facing `yaw_deg`: where + Rz(yaw) (relative, less `below_root_cm`).
/// shortcut: this static origin omits animated WaveOffset; include it when the server models water waves.
/// It is where the server has the walker
/// (`position_current`) for its own questions -- range, aggro, zones, the
/// next view, where a cast looks for water -- and the players who see them
/// are told the relative place itself, on the base they hold. Across the
/// deck an error up to the ship's size is harmless; in height it must stay
/// within the fishing window round the feet (config/fishing.json: the water
/// 8 m under them to 1.5 m over them), or a cast from the deck is refused.
std::array<double, 3> deck_world_point_below(const std::array<double, 3>& where, double yaw_deg,
                                             const std::array<double, 3>& relative, double below_root_cm);

/// World detachment point when a helmsman leaves a boat's helm (#2006): rotates the vessel's ship-root-local
/// `dismount_offset_cm` (derived from `attach`/`MountSocket` + `CollisionCylinder` + retail capsule height) by `yaw_deg`
/// around `where`, or falls back to `where + (0, 0, kRiderSeatHeightCm)` for Rowboats and vessels without an offset.
std::array<double, 3> ship_helm_dismount_point(const std::array<double, 3>& where, double yaw_deg,
                                               const std::optional<std::array<double, 3>>& dismount_offset_cm);

}  // namespace aoc::net
