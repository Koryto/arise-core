// ============================================================================
//  world/restricted_volumes.h
//
//  Boxes in the world a player's move may not enter (#1565, #1566: Carphin's
//  vines and back entrance, where players jump past the way the city is meant to be
//  entered). The client computes its own collision from the cooked level and the
//  server has no map to edit, so a wall here is the server's answer to a move: the
//  move is refused and the player is put back where the server last accepted them
//  (GameServer::judge_movement, the movement judge's correction; docs/moving-a-player.md,
//  docs/anticheat.md "Movement").
//
//  The rule, `refuses(from, to)`: a move from `from` to `to` is refused by a volume when
//    * `from` is outside the volume, and
//    * `to` is inside it, or the segment from `from` to `to` crosses it.
//  A move that starts inside a volume is never refused by it: a character who logs in
//  inside a box (or is teleported into one) can walk out and is not trapped. A move
//  that ends above the box's top, or passes beside it, is not refused.
//
//  Who is asked: every move of a player, on foot, ridden on a mount, a boat or a wagon, and the
//  first move after any of them -- measured from the place the server last accepted the player at
//  (`ClientState::position_current`), never from a movement gate's own anchor, which differs from
//  it exactly when something else moved the pawn (a seat, a dismount, a move the position check
//  put back) and would let that move in unasked. A player the server has not placed yet, and a GM
//  walking through the world (!noclip), are not held. The question is `VolumeHold::ask`
//  (world/volume_hold.h), which every caller asks instead of `refuses` directly: it also holds
//  what a player's refusal leaves behind (a hold that keeps a ridden-past box closed to the first
//  step on foot) and puts the moves whose start the server does not know to `refuses_arrival`.
//
//  The boxes are `config/world/restricted-volumes.json`, deployed beside the binary
//  with the rest of config/world. Each is a box of centre `center_cm`, half sizes
//  `half_extent_cm` (cm, x y z) and a rotation about the vertical `yaw_deg`.
//
//  Pure data and arithmetic: no globals, no clock, no I/O but `load`.
// ============================================================================
#pragma once
#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::world {

struct RestrictedVolume {
    std::string id;                          // `carphin_vines`: what the log says
    std::array<double, 3> center_cm{};
    std::array<double, 3> half_extent_cm{};  // each > 0
    double yaw_deg = 0;                      // rotation of the box about the vertical, degrees

    /// Whether `point` is inside the box, its faces included.
    bool contains(const std::array<double, 3>& point) const;
    /// Whether the segment `from` to `to` has a point inside the box (an end included).
    bool crossed_by(const std::array<double, 3>& from, const std::array<double, 3>& to) const;
};

class RestrictedVolumes {
public:
    static constexpr int kSchemaVersion = 1;
    /// A guard against a file that is not what it claims, not a limit the game sets.
    static constexpr size_t kLimit = 256;

    /// Throws std::runtime_error (or nlohmann's own exception for a field of the wrong type) for a file that is not
    /// well formed: another schema_version, no `volumes` array, more than kLimit, an id missing, empty or repeated,
    /// a centre or a half size that is not three finite numbers (a centre inside the world, a half size above 0 and
    /// within the world: the bound a client's reported place must lie within, `aoc::net::valid_character_position`).
    static RestrictedVolumes from_json(const nlohmann::json& doc);
    static RestrictedVolumes load(const std::filesystem::path& path);

    const std::vector<RestrictedVolume>& volumes() const { return volumes_; }
    bool empty() const { return volumes_.empty(); }

    /// The first volume that refuses a move from `from` to `to` (the rule above); null when none does.
    const RestrictedVolume* refuses(const std::array<double, 3>& from, const std::array<double, 3>& to) const;

    /// The volume a PLAYER's move arrives in, for a move whose START the server does not know (datagrams were lost before it, a teleport the
    /// client never took left `position_current` at its destination: world/volume_hold.h): the straight line from the last accepted place is not
    /// the path taken, so only whether `to` lies inside a box is asked (a point test). A GM walking through the world, and a player the server has
    /// not placed, are filtered out by `VolumeHold::ask` before it gets here.
    const RestrictedVolume* refuses_arrival(const std::array<double, 3>& to) const;

private:
    std::vector<RestrictedVolume> volumes_;
};

} // namespace aoc::world
