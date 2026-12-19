#include "net/boats/ship_view.h"

#include "features/anticheat/data/vehicle_rules.h"
#include "net/boats/ship_layout.h"
#include "protocol/emit/mount_link_codec.h"

#include <algorithm>
#include <cmath>

namespace aoc::net {

bool ShipView::known(uint64_t current_launch) const {
    return opened && !retiring && actor.ObjectId && launch && launch == current_launch;
}

std::vector<size_t> ship_parts_owed(const ShipView& view, const ShipObserverOpen& open, uint64_t current_launch) {
    std::vector<size_t> owed;
    if (!view.known(current_launch) || !view.extras_sent) return owed;
    for (size_t i = 0; i < open.attachments.size(); ++i) {
        const auto actor = open.attachments[i].actor.ObjectId;
        if (!actor) continue;
        const bool begun = std::any_of(view.parts.begin(), view.parts.end(),
                                       [actor](const ShipPartView& part) { return part.actor == actor; });
        if (!begun) owed.push_back(i);
    }
    return owed;
}

std::vector<ShipViewerMap> ship_viewer_maps(bool helm_open, bool climb_parts) {
    std::vector<ShipViewerMap> owed;
    if (helm_open)
        owed.push_back({ShipLayout::kInteractable, aoc::protocol::emit::MountLinkCodec::kRiderZone, false, true});
    if (climb_parts)
        for (const auto part : {ShipLayout::kRampInteract1, ShipLayout::kRampInteract2, ShipLayout::kLadderInteract1})
            owed.push_back({part, 0, true, true});
    return owed;
}

std::vector<ShipViewerMap> ship_caravel_climb_maps() {
    return {{ShipLayout::kCaravelLadderInteract1, 0, true, true},
            {ShipLayout::kCaravelLadderInteract2, 0, true, true}};
}

double ship_view_radius(double radius_cm, bool held, bool hysteresis) {
    const auto radius = std::max(0.0, radius_cm);
    return held && hysteresis ? radius * kShipKeepRadiusScale : radius;
}

bool ship_in_view(const std::array<double, 3>& viewer, const std::array<double, 3>& boat, double radius_cm) {
    const auto radius = std::max(0.0, radius_cm);
    const auto dx = boat[0] - viewer[0], dy = boat[1] - viewer[1], dz = boat[2] - viewer[2];
    return dx * dx + dy * dy + dz * dz <= radius * radius;
}

bool ship_movement_owed(const std::optional<std::array<double, 4>>& sent, const std::array<double, 3>& where,
                        double yaw, double min_move_cm, double min_turn_deg) {
    if (!sent) return true;
    const auto& s = *sent;
    const auto dx = where[0] - s[0], dy = where[1] - s[1], dz = where[2] - s[2];
    if (dx * dx + dy * dy + dz * dz >= min_move_cm * min_move_cm) return true;
    auto turn = std::fmod(std::fabs(yaw - s[3]), 360.0);
    if (turn > 180.0) turn = 360.0 - turn;
    return turn >= min_turn_deg;
}

std::optional<ShipRiderStep> ship_rider_step(const std::optional<uint64_t>& sent, uint64_t rider_now, bool own_seat) {
    if (own_seat) {
        // Only a body shown seated is owed a take-off; "nobody shown" (unset or 0) owes nothing, never an empty RiderPtr.
        if (sent && *sent) return ShipRiderStep{0, true};
        return std::nullopt;
    }
    // Owed when never told, or told another rider (0: nobody) than `rider_now`.
    if (sent && *sent == rider_now) return std::nullopt;
    return ShipRiderStep{rider_now, false};
}

std::optional<ShipRelayUpdate> ship_relay_step(const aoc::players::MoveStream& moves, double yaw, ShipRelayState& relay,
                                               std::chrono::steady_clock::time_point now) {
    if (!moves.seq || now < relay.next_relay) return std::nullopt;
    ShipRelayUpdate update;
    update.location = moves.location;
    update.yaw = yaw;
    update.clock = moves.clock;
    if (moves.seq != relay.relayed_seq) {
        relay.relayed_seq = moves.seq;
        relay.fresh_at = now;
        const auto velocity = moves.current_velocity();
        const bool moving = moves.wants_move() || std::hypot(velocity[0], velocity[1], velocity[2]) >= 1.0;
        if (moving) {
            update.velocity = velocity;
            update.input = moves.input;
        } else if (!relay.relay_moving && !ship_movement_owed(relay.relayed, moves.location, yaw)) {
            return std::nullopt;   // standing where it was told it stands
        }
        relay.relay_moving = moving;
    } else {
        if (!relay.relay_moving || now - relay.fresh_at < std::chrono::milliseconds(kShipRelayIdleMs)) return std::nullopt;
        relay.relay_moving = false;   // the moves stopped: one update at rest
    }
    if (relay.relay_moving) relay.moved_at = now;
    // The next step is one after this was due; one a step or more late starts again from now and does not catch up.
    const auto step = std::chrono::milliseconds(kShipRelayStepMs);
    relay.next_relay = relay.next_relay + step > now ? relay.next_relay + step : now + step;
    relay.relayed = std::array<double, 4>{update.location[0], update.location[1], update.location[2], yaw};
    return update;
}

bool ship_relay_active(const ShipRelayState& relay, std::chrono::steady_clock::time_point now) {
    return relay.relay_moving || (relay.moved_at != std::chrono::steady_clock::time_point{} &&
                                  now - relay.moved_at < std::chrono::milliseconds(kShipRelayIdleMs));
}

std::optional<uint64_t> ship_part_of(const protocol::emit::FIntrepidNetworkGUID& ship, uint64_t base_object,
                                     uint32_t base_server, uint32_t base_randomizer) {
    if (!ship.ObjectId || base_server != ship.ServerId || base_randomizer != ship.Randomizer ||
        base_object < ship.ObjectId || base_object - ship.ObjectId >= ShipLayout::kSpan)
        return std::nullopt;
    return base_object - ship.ObjectId;
}

namespace {

// BP_CorsairBase spline poses + ICD_Corsair_* points/radii (docs/boats.md "Corsair climbing"), and
// BP_CaravelBase composed Ladder1/2 + ClimbSpline1/2 poses + ICD_Caravel_Ladder1/2 points/radii (CL439850).
constexpr std::array<ShipClimb, 5> kShipClimbs{{
    {ShipLayout::kRampInteract1, ShipLayout::kRampSpline1, {-1232.5721, 253.81784, 35.89671}, 22.988867, 1.9254794e-18,
     {-1111.003769, 260.765728, -418.993721}, 350.0},
    {ShipLayout::kRampInteract2, ShipLayout::kRampSpline2, {-1232.5721, -253.81784, 35.89671}, 22.988869, 0.0,
     {-1111.003769, -260.765728, -418.993721}, 350.0},
    {ShipLayout::kLadderInteract1, ShipLayout::kLadderSpline1, {465.0, -390.0, -135.0}, 90.0, 450.0,
     {464.548032, -388.904405, -501.74569}, 300.0},
    {ShipLayout::kCaravelLadderInteract1, ShipLayout::kCaravelClimbSpline1, {361.1912, 377.0925, -36.6899}, 90.0, -90.0,
     {410.258257, 383.036841, -193.569585}, 300.0},
    {ShipLayout::kCaravelLadderInteract2, ShipLayout::kCaravelClimbSpline2, {359.9387, -391.2880, -37.9751}, 90.0, 90.0,
     {410.258257, -383.036841, -193.569585}, 300.0},
}};

bool is_caravel_climb_part(uint64_t part) {
    return part == ShipLayout::kCaravelClimbSpline1 || part == ShipLayout::kCaravelClimbSpline2;
}

}  // namespace

const ShipClimb* ship_climb_by_interactable(uint64_t part) {
    for (const auto& climb : kShipClimbs)
        if (climb.interactable_part == part) return &climb;
    return nullptr;
}

const ShipClimb* ship_climb_by_base(uint64_t part) {
    for (const auto& climb : kShipClimbs)
        if (climb.spline_part == part) return &climb;
    return nullptr;
}

double deck_base_below_root_cm(uint64_t part, bool rowboat, bool caravel) {
    if (part == ShipLayout::kMesh)
        return rowboat ? kRowboatMeshBelowRootCm : (caravel ? kCaravelMeshBelowRootCm : kShipMeshBelowRootCm);
    // BP_CorsairBase attaches SM_Hull to CharacterMesh0 at hullSocket (0,0,0 on bone hull, 0,0,0 in SK_MerchantShip_Type1_Skeleton).
    if (!rowboat && !caravel && part == ShipLayout::kSmHull) return kShipMeshBelowRootCm;
    return 0.0;
}

bool normalize_ship_deck_base(const protocol::emit::FIntrepidNetworkGUID& ship, bool rowboat,
                               aoc::wire::PackedCharacterMove& move, bool caravel) {
    const auto part = ship_part_of(ship, move.base_object, move.base_server, move.base_randomizer);
    if (!move.based || !part) return false;
    if (!move.base_inline) {
        if (*part == ShipLayout::kMesh || *part == ShipLayout::kWaterShape) return true;
        if (!rowboat && !caravel && !move.has_base_bone &&
            (*part == ShipLayout::kSmHull || *part == ShipLayout::kSmWheel || *part == ShipLayout::kSmRudder))
            return true;
        // GetClimbSpline casts the movement base itself to ClimbSplineComponent; never alias it to the mesh.
        return !rowboat && !move.has_base_bone && ship_climb_by_base(*part);
    }
    if (*part != 0) return false;
    using Base = aoc::wire::PackedCharacterMove::BaseSubobject;
    switch (move.base_subobject) {
    case Base::CharacterMesh0:
        move.base_object = ShipLayout::at(ship, ShipLayout::kMesh).ObjectId;
        break;
    case Base::CollisionCylinder:
        if (move.has_base_bone) return false;
        // GetMovementBaseTransform (protocol-ref) uses rotation/translation, not scale; these origins share the root's rotation.
        if (caravel && !rowboat) {
            move.location[0] += kCaravelMeshForwardCm;
            move.location[2] -= kCaravelMeshBelowRootCm;
        } else {
            move.location[2] -= rowboat ? kRowboatCylinderBelowRootCm : kShipMeshBelowRootCm;
        }
        [[fallthrough]];
    case Base::WaterShapeComponent:
        move.base_object = ShipLayout::at(ship, ShipLayout::kWaterShape).ObjectId;
        break;
    case Base::SmHull:
        if (rowboat || caravel || move.has_base_bone) return false;
        move.base_object = ShipLayout::at(ship, ShipLayout::kSmHull).ObjectId;
        break;
    case Base::SmWheel:
        if (rowboat || caravel || move.has_base_bone) return false;
        move.base_object = ShipLayout::at(ship, ShipLayout::kSmWheel).ObjectId;
        break;
    case Base::SmRudder:
        if (rowboat || caravel || move.has_base_bone) return false;
        move.base_object = ShipLayout::at(ship, ShipLayout::kSmRudder).ObjectId;
        break;
    default:
        return false;
    }
    move.base_inline = false;
    move.base_cylinder = false;
    move.base_subobject = Base::Unknown;
    return true;
}

std::array<double, 3> ship_deck_world_point(const std::array<double, 3>& where, double yaw_deg,
                                            const std::array<double, 3>& relative, uint64_t part, bool rowboat,
                                            bool caravel) {
    if (!rowboat && !caravel && part == ShipLayout::kSmWheel) {
        // SK_MerchantShip_Type1_Skeleton: helm (-1141.9648, 0.08480835, 577.13214), identity rot, + wheelSocket (-3.2991023, 0, 0).
        const std::array<double, 3> on_mesh{relative[0] - 1145.2639023, relative[1] + 0.08480835, relative[2] + 577.13214};
        return deck_world_point_below(where, yaw_deg, on_mesh, kShipMeshBelowRootCm);
    }
    if (!rowboat && !caravel && part == ShipLayout::kSmRudder) {
        // SK_MerchantShip_Type1_Skeleton: rudder (-1212.448, 0, 140.88156), Q=(0.41546717, -0.41546717, 0.57217747, -0.57217747), rudderSocket (0,0,0).
        constexpr double qx = 0.41546717, qy = -0.41546717, qz = 0.57217747, qw = -0.57217747;
        const double tx = 2.0 * (qy * relative[2] - qz * relative[1]);
        const double ty = 2.0 * (qz * relative[0] - qx * relative[2]);
        const double tz = 2.0 * (qx * relative[1] - qy * relative[0]);
        const std::array<double, 3> on_mesh{
            -1212.448 + relative[0] + qw * tx + (qy * tz - qz * ty),
            relative[1] + qw * ty + (qz * tx - qx * tz),
            140.88156 + relative[2] + qw * tz + (qx * ty - qy * tx)};
        return deck_world_point_below(where, yaw_deg, on_mesh, kShipMeshBelowRootCm);
    }
    const auto* climb = rowboat ? nullptr : ship_climb_by_base(part);
    if (!climb) {
        if (!rowboat && caravel && part == ShipLayout::kMesh) {
            const std::array<double, 3> shifted{relative[0] + kCaravelMeshForwardCm, relative[1], relative[2]};
            return deck_world_point_below(where, yaw_deg, shifted, kCaravelMeshBelowRootCm);
        }
        return deck_world_point_below(where, yaw_deg, relative, deck_base_below_root_cm(part, rowboat, caravel));
    }
    // GetMovementBaseTransform (protocol-ref) ignores scale; each spline is attached to CharacterMesh0's Hull socket.
    constexpr double kDegrees = 3.14159265358979323846 / 180.0;
    const double cp = std::cos(climb->pitch_deg * kDegrees), sp = std::sin(climb->pitch_deg * kDegrees);
    const double cy = std::cos(climb->yaw_deg * kDegrees), sy = std::sin(climb->yaw_deg * kDegrees);
    const double forward = cp * relative[0] - sp * relative[2];
    const bool caravel_climb = caravel || is_caravel_climb_part(part);
    const std::array<double, 3> on_mesh{
        climb->spline_origin[0] + (caravel_climb ? kCaravelMeshForwardCm : 0.0) + cy * forward - sy * relative[1],
        climb->spline_origin[1] + sy * forward + cy * relative[1],
        climb->spline_origin[2] + sp * relative[0] + cp * relative[2]};
    return deck_world_point_below(where, yaw_deg, on_mesh,
                                  caravel_climb ? kCaravelMeshBelowRootCm : kShipMeshBelowRootCm);
}

std::array<double, 3> deck_world_point_below(const std::array<double, 3>& where, double yaw_deg,
                                             const std::array<double, 3>& relative, double below_root_cm) {
    constexpr double kDegrees = 3.14159265358979323846 / 180.0;
    const double c = std::cos(yaw_deg * kDegrees), s = std::sin(yaw_deg * kDegrees);
    const double z = relative[2] - below_root_cm;
    return {where[0] + c * relative[0] - s * relative[1], where[1] + s * relative[0] + c * relative[1], where[2] + z};
}

std::array<double, 3> ship_helm_dismount_point(const std::array<double, 3>& where, double yaw_deg,
                                               const std::optional<std::array<double, 3>>& dismount_offset_cm) {
    if (dismount_offset_cm) return deck_world_point_below(where, yaw_deg, *dismount_offset_cm, 0.0);
    return {where[0], where[1], where[2] + aoc::protocol::emit::MountLinkCodec::kRiderSeatHeightCm};
}

double rowboat_waterline_z(double deploy_z, std::optional<double> water_surface_z) {
    return (water_surface_z ? *water_surface_z : deploy_z) + kRowboatWaterlineOffsetCm;
}

std::array<double, 3> clamp_deck_summon_offset(const std::array<double, 3>& on_relative, double step_x, double step_y,
                                               double deck_yaw_deg, DeckSummonKind kind, bool on_mesh) {
    constexpr double kDegrees = 3.14159265358979323846 / 180.0;
    const double c = std::cos(deck_yaw_deg * kDegrees), s = std::sin(deck_yaw_deg * kDegrees);
    const double x = on_relative[0] + c * step_x + s * step_y;
    const double y = on_relative[1] - s * step_x + c * step_y;
    const double z = std::clamp(on_relative[2], -aoc::anticheat::kDeckBelowCm, aoc::anticheat::kDeckAboveCm);
    switch (kind) {
    case DeckSummonKind::Rowboat: {
        // BP_RowBoatBase WaterShapeComponent scaled half-extents: 200 x 80 cm (400*0.5 x 200*0.4).
        // Keep summoned mounts/mules inside the hull and anchored to deck floor height (never hovering at gunwale Z).
        constexpr double kRowboatSummonHalfLengthCm = 120.0;
        constexpr double kRowboatSummonHalfWidthCm = 45.0;
        const double floor_z = on_mesh ? kRowboatDeckStandZCm : (kRowboatDeckStandZCm - kRowboatMeshBelowRootCm);
        return {std::clamp(x, -kRowboatSummonHalfLengthCm, kRowboatSummonHalfLengthCm),
                std::clamp(y, -kRowboatSummonHalfWidthCm, kRowboatSummonHalfWidthCm), floor_z};
    }
    case DeckSummonKind::Ship:
        // Ships (Corsair/Caravel) keep the full anticheat deck envelope (+/-2500 x +/-800 cm) so deck & ladder-spline
        // mount summons (e.g. ladder at X=465, Y=-390 + 620 cm forward step) stay unclamped.
        return aoc::anticheat::clamp_deck_offset({x, y, z});
    case DeckSummonKind::Caravan: {
        constexpr double kCaravanSummonHalfLengthCm = 280.0;
        constexpr double kCaravanSummonHalfWidthCm = 140.0;
        return {std::clamp(x, -kCaravanSummonHalfLengthCm, kCaravanSummonHalfLengthCm),
                std::clamp(y, -kCaravanSummonHalfWidthCm, kCaravanSummonHalfWidthCm), z};
    }
    }
    return aoc::anticheat::clamp_deck_offset({x, y, z});
}

}  // namespace aoc::net
