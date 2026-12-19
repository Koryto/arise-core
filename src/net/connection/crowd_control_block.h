#pragma once
// The block that puts one crowd-control decision on the wire.
//
// `decide_crowd_control_send` (net/connection/crowd_control_shadow.h) picks the
// shape a change takes for one connection; this turns the shape into bytes.
// Three senders put a decision on the wire -- a creature's watchers
// (`GameServer::send_crowd_control_state`), a character's own view
// (`GameServer::publish_character_crowd_control`) and the views of a player's
// body (`RemotePlayers::send_view_crowd_control`) -- and each used to switch
// on the decision to the codec's call itself. It sits beside the decision and
// not in the codec because which shape a change takes is not the codec's call
// (protocol/emit/crowd_control_state_codec.h, `snare_value_properties`).
#include "net/connection/crowd_control_shadow.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include <cstdint>

namespace aoc::net {

// The codec's block for the shape `decision` names, addressed to the stats
// component by its owner triple: `CrowdControlStateCodec::component_at` for
// the full group, `component_at_snare` for StatusFlags beside SnareValue,
// `component_at_snare_value` for SnareValue alone, each from the members of
// `state` that shape carries.
//
// `kNothing` has no block of its own: every sender returns before asking for
// one, and a caller that asks anyway gets the full group, as the switch this
// replaced gave it. Throws `std::invalid_argument` for a zero
// `component_guid`, as the codec does for every shape.
aoc::protocol::emit::BunchWriter crowd_control_block(CrowdControlSend decision, uint64_t component_guid,
                                                      uint32_t server_id, uint32_t randomizer,
                                                      const aoc::protocol::emit::CrowdControlState& state);

// A push's start or clear (`CrowdControlStateCodec::component_at_displacement`,
// the 898-bit group of frames 162/192), with `status_flags` the OR of what
// stands: `GameServer::send_npc_displacement`'s one shape. Not a decision of
// `decide_crowd_control_send`'s: a push's start and end each send it once.
aoc::protocol::emit::BunchWriter displacement_block(uint64_t component_guid, uint32_t server_id,
                                                     uint32_t randomizer, uint8_t status_flags,
                                                     const aoc::protocol::emit::CrowdControlDisplacement& state);

}  // namespace aoc::net
