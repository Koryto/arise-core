#pragma once
// What the owner's own client says about how its character moves, kept per connection so the players who watch it
// can be told the same (docs/remote-players.md "Movement"). Fed with the newest trusted move of each packet on the
// pawn's channel (game_server_receive.inl); never with a mount's moves (a rider's body is driven by the mount).
//
// The point is the velocity. The server used to derive one from its own samples, 64-80 ms apart, of a position that
// arrives every 41-97 ms: it saw zero, one or two moves per sample, so the speed pulsed between 543 and 770 cm/s
// around a steady 600, and the viewer's client extrapolates with whatever velocity it is told (its remote pawn is a
// predicting proxy: protocol notes). Between two consecutive moves, Delta location / Delta
// client timestamp is the speed the body really had.
#include "protocol/wire/packed_character_move.h"
#include "world/contender_ground.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

namespace aoc::players {

struct MoveStream {
    /// The longest gap between two moves a velocity is still derived across. A client sends a move every 41-97 ms
    /// while it moves (p10-p90) and about every 210 ms while it stands, so a longer gap is a stall or a reset, not
    /// two neighbouring moves. Ours, from those spacings (docs/remote-players.md "Movement").
    static constexpr double kMaxSpanSeconds = 0.25;
    /// The longest displacement between two neighbouring moves that is a step and not a jump (a teleport, a Blink): the
    /// client's own NoSmoothUpdateDistance, 1000 cm, over which its proxy snaps instead of gliding (memory read of the
    /// live client, docs/remote-players.md "Movement"). Divided by a move's few milliseconds a jump would be a
    /// velocity of hundreds of metres a second, which the viewer's proxy would extrapolate.
    static constexpr double kMaxStepCm = 1000.0;
    /// The shortest gap two moves are neighbours across: a client sends one every 41 ms at the fastest (p10), so a gap
    /// under 8 ms is a duplicate or a forged timestamp. With kMaxStepCm it bounds a derived speed at 1000 / 0.008 =
    /// 125000 cm/s, below what the codec writes (NpcEmitter::rep_movement throws over 1e7, npc_emitter.cpp:236). Ours.
    static constexpr double kMinSpanSeconds = 0.008;
    /// The fastest speed a derived velocity is ever stated at, cm/s (its magnitude is scaled down to it). The fastest known
    /// legitimate movement of a body in this repo: a walk is 450-750 (docs/game/re/actor-control.md:78), a creature's
    /// run 1800 (docs/replicated-movement.md:103); nothing records a player's fall or charge, so the cap is ours,
    /// 5000 -- nearly three times the fastest known, a thousand times below the codec's limit.
    static constexpr double kMaxSpeedCmS = 5000.0;
    /// How long a velocity that no neighbouring pair has refreshed is still stated, in the clock's seconds: the stall
    /// window RemotePlayers::kStall also uses (250 ms). After it `current_velocity` is zero.
    static constexpr double kStaleSeconds = 0.25;
    /// What the proxy clock advances by when the client's timestamp does not (a periodic reset of the client's
    /// move clock, or a reordered move): the median move spacing, 78 ms.
    static constexpr double kBackwardStepSeconds = 0.078;
    /// Default EMovementMode MOVE_Walking (client type layout). Grounded modes use
    /// grounded_movement_mode (world/contender_ground.h), including NavWalking and the packed ground-mode flag.
    static constexpr uint8_t kWalking = 1;

    /// Moves taken in so far: a dirty counter, one more for every `take`. A reader compares it with the value it saw.
    uint64_t seq = 0;
    /// The newest move: its client timestamp (seconds, a float on the wire), place, Acceleration, the four input
    /// bits and movement mode.
    double timestamp = 0;
    std::array<double, 3> location{};
    std::array<double, 3> acceleration{};
    uint8_t input = 0;
    uint8_t mode = kWalking;
    /// cm/s, Delta location / Delta timestamp of the newest two moves when they were neighbours (kMinSpanSeconds <= Delta
    /// <= kMaxSpanSeconds, the same movement mode, a step of at most kMaxStepCm), at most kMaxSpeedCmS. Zero when the
    /// pair was not neighbours in time or place (a stall, a reset, a jump: the old velocity is not the body's now). Kept
    /// on a pure change of movement mode (a takeoff keeps its horizontal speed), with the vertical part dropped on landing.
    /// `velocity_fresh`: the newest pair derived it. `velocity_clock`: the clock when it last did.
    std::array<double, 3> velocity{};
    bool velocity_fresh = false;
    double velocity_clock = 0;
    /// A clock that follows the moves' timestamps and never runs backwards: what handle 31 of an update says.
    double clock = 0;
    /// The ship's deck the newest move stands on (GameServer::deck_move, docs/boats.md 4.12 "On the deck"): the part it
    /// names as its base (object id, server id, randomizer), whether on its "Root" bone, the place on it the client sent,
    /// and the ship's facing the server turned that by. None for a move in the world. The players who see the walker and
    /// hold the ship are told this place on this part, not `location` (RemotePlayers::movement).
    struct Deck {
        uint64_t object = 0;
        uint32_t server = 0, randomizer = 0;
        bool root_bone = false;
        std::array<double, 3> relative{};
        double ship_yaw_deg = 0;
        bool hull_bone = false;
    };
    std::optional<Deck> deck;

    /// Whether the player is asking to move: the client sends acceleration and input as zero together when the
    /// player lets go, and both nonzero while a direction is held.
    bool wants_move() const {
        return input != 0 || acceleration[0] != 0.0 || acceleration[1] != 0.0 || acceleration[2] != 0.0;
    }
    /// The velocity to state: `velocity` while a neighbouring pair refreshed it within kStaleSeconds, else zero, so no
    /// combination of mode changes and unusable timestamps keeps an old value going.
    std::array<double, 3> current_velocity() const {
        return clock - velocity_clock <= kStaleSeconds ? velocity : std::array<double, 3>{};
    }
    /// Off the ground (a jump, a fall, a knock-up): the body moves without input.
    bool airborne() const { return !aoc::world::grounded_movement_mode(mode); }

    /// Zeroes velocity, acceleration and input (root or movement-judge correction) so viewers stop immediately (#1568).
    void stop() {
        if (seq == 0) return;
        velocity = {};
        velocity_fresh = false;
        acceleration = {};
        input = 0;
        ++seq;
    }

    void take(const aoc::wire::PackedCharacterMove& move) {
        float stamp = 0;
        std::memcpy(&stamp, &move.timestamp_bits, sizeof(stamp));
        const double t = stamp;
        if (seq == 0) {
            clock = t;
            velocity_clock = t;
            velocity_fresh = false;
        } else {
            const double span = t - timestamp;
            double delta[3];
            for (size_t axis = 0; axis < 3; ++axis) delta[axis] = move.location[axis] - location[axis];
            if (move.on_deck && deck && deck->object == move.base_object) {
                // Two moves on the same deck: the step is the walk on it, the relative step turned by the ship's facing.
                // The viewer's client adds the deck's own motion through the base; the world step would count it twice.
                constexpr double kDegrees = 3.14159265358979323846 / 180.0;
                const double c = std::cos(move.deck_ship_yaw_deg * kDegrees), s = std::sin(move.deck_ship_yaw_deg * kDegrees);
                double dx = move.deck_location[0] - deck->relative[0];
                const double dy = move.deck_location[1] - deck->relative[1];
                double dz = move.deck_location[2] - deck->relative[2];
                if (move.deck_base_pitch_deg != 0) {
                    const double cp = std::cos(move.deck_base_pitch_deg * kDegrees), sp = std::sin(move.deck_base_pitch_deg * kDegrees);
                    const double forward = cp * dx - sp * dz;
                    dz = sp * dx + cp * dz;
                    dx = forward;
                }
                delta[0] = c * dx - s * dy;
                delta[1] = s * dx + c * dy;
                delta[2] = dz;
            }
            const double step = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
            const bool neighbours = span >= kMinSpanSeconds && span <= kMaxSpanSeconds && step <= kMaxStepCm;
            velocity_fresh = neighbours && move.movement_mode == mode;
            clock += span > 0 ? span : kBackwardStepSeconds;
            if (velocity_fresh) {
                for (size_t axis = 0; axis < 3; ++axis) velocity[axis] = delta[axis] / span;
                const double speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
                if (speed > kMaxSpeedCmS)
                    for (auto& value : velocity) value *= kMaxSpeedCmS / speed;
                // Walking, a character's velocity is flat: UE's PhysWalking keeps it horizontal after every step
                // (MaintainHorizontalGroundVelocity), and the slope is the floor's to give. A climb rate stated here sent
                // a viewer's copy of a body it held as falling (no floor named: a town, a rock, the gate) up into the
                // air until the next update put it back -- "they bunny hop running up hill" (2026-11-09).
                if (aoc::world::grounded_movement_mode(move.movement_mode)) velocity[2] = 0;
                velocity_clock = clock;
            } else if (!neighbours) {
                velocity = {};
            } else if (aoc::world::grounded_movement_mode(move.movement_mode)) {
                velocity[2] = 0;   // landed: the fall's vertical speed is not the walk's
            }
        }
        timestamp = t;
        location = move.location;
        acceleration = move.acceleration;
        input = move.input;
        mode = move.movement_mode;
        if (move.on_deck)
            deck = Deck{move.base_object, move.base_server, move.base_randomizer, move.base_bone_root,
                        move.deck_location, move.deck_ship_yaw_deg, move.base_bone_hull};
        else
            deck.reset();
        ++seq;
    }
};

}  // namespace aoc::players
