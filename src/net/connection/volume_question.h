#pragma once
// The question every move of a player asks of the restricted volumes (world/restricted_volumes.h, docs/restricted-volumes.md "Who is asked"), and
// the line the log says when it is refused. Two callers, one question: the pawn's own moves (`GameServer::judge_movement`) and a rider's -- a
// mount's, a boat's, a wagon's (`GameServer::try_parse_bunch`) -- so a ride is asked exactly as a step on foot is, of the same player's
// `VolumeHold` and from the same place.
#include "world/volume_hold.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

struct ClientState;

namespace aoc::net::world_state {
class WorldState;
}

namespace aoc::net {

/// Whether a move of `cs`'s player to `to` is refused, and by what: `cs.volume_hold.ask(volumes, cs.position_current, to, no_clip, drop_epoch)`,
/// where `no_clip` is a GM walking through the world (`Character::gm_no_clip`, read through `characters`) and `drop_epoch` the server's count of
/// inbound stretches that lost datagrams. Nothing is refused for a bot, as on foot. A refusal is said once, at debug level (a player pushing
/// against the wall sends a move every frame): `[RestrictedVolumes] <name> refused a <kind> into <box>`, or `... away from the place the last
/// refusal held it at` when only the hold kept the move back. `kind` is what the move is called there: "move" on foot, "ride" on a vehicle.
/// Call it BEFORE `follow_move` writes the move.
aoc::world::VolumeHold::Answer ask_volumes(const aoc::world::RestrictedVolumes& volumes, ClientState& cs, const std::string& key,
                                           const aoc::net::world_state::WorldState& characters, const std::array<double, 3>& to,
                                           uint64_t drop_epoch, std::string_view kind);

}  // namespace aoc::net
