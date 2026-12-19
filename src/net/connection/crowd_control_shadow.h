#pragma once
// What one connection has actually been sent of a creature's crowd-control
// state. Retail's own property replication is per connection -- a handle
// moves for a watcher once, against what THAT watcher's own channel was
// last told, not a value every watcher shares (docs/open-defects.md, "A
// tripped creature does not fall down") -- and of the seven handles
// `CrowdControlState` can carry (protocol/emit/crowd_control_state_codec.h,
// the file comment there), only two ever travel without the other five:
// StatusFlags and SnareValue, in a snare-only change. This is what a
// connection's own shadow needs to hold to tell the three snare-only wire
// shapes apart, no more -- not the six animating members, which travel
// together or not at all and are never withheld for "not having changed"
// (`CrowdControlSend::kFull` below always sends them).
//
// Two places know *why* a change happened -- whether the record that
// triggered it animates at all: `GameServer::send_crowd_control_state`, for a
// creature, and `GameServer::publish_character_crowd_control`, for a player
// (both defined in features/combat/net/game_server_combat.cpp). Each asks
// `is_snare_only_change` below and hands the answer in as `snare_only`; the
// player's goes on to `RemotePlayers::crowd_control_changed`
// (features/players/net/remote_players.cpp), which passes it to
// `decide_crowd_control_send` for each watcher's own shadow. Deciding which
// of the shapes a snare-only change takes, once handed that and the two
// members that might have moved, needs nothing this file was not already
// given.
#include "protocol/emit/crowd_control_animation_request.h"
#include <cstdint>
#include <optional>

namespace aoc::net {

// A connection's own record of a creature's crowd-control state, empty
// until something is actually sent (a fresh open, or a re-open after
// `GameServer::release_channel` erased the old one).
struct CrowdControlShadow {
    std::optional<uint8_t> status_flags;
    std::optional<float> snare_value;
};

// The four things one change can put on the wire for one connection
// (`CrowdControlStateCodec`): the full six-member animating group, the
// StatusFlags-and-SnareValue pair, SnareValue alone, or nothing at all --
// a snare-only change that moved neither member since this connection's
// own shadow was last updated. That last shape matters because a stacking
// override re-application removes the old effect with its replacement
// already standing and then shows the new one (net/effect_engine.h,
// `EffectHolder::hold`'s remove-then-add), so one landing can call
// `GameServer::send_crowd_control_state` twice for the same combined
// state; without this, the second call resent the first one's bytes for
// no reason (docs/open-defects.md, "A tripped creature does not fall
// down").
enum class CrowdControlSend { kFull, kFlagsAndSnareValue, kSnareValueAlone, kNothing };

// Whether a change is a pure snare to the client: the record that triggered it
// snares (`CrowdControlRecord::snares()`) and asks for no animation that has
// an end lead (`CrowdControlStateCodec::end_lead`; of the five requests, only
// a stun and a trip have one). Such a change travels as one of the snare-only
// shapes below, any other in full. Both senders ask it, so a creature and a
// player cannot part ways on what counts as a snare. The record's two facts
// arrive as values, `snares()` and `request()`, so that this file does not
// depend on `CrowdControlRecordCatalog`, whose `request()` is defined in
// aoc_abilities, a library `aoc_connection` does not link.
bool is_snare_only_change(bool snares, aoc::protocol::emit::CrowdControlAnimationRequest request);

// Which shape a change takes for one connection, from what its shadow
// already holds.
//
// `snare_only` is the sender's own call (`is_snare_only_change`), not this
// function's: when it is false the record that triggered the change
// animates a stun or a trip (or nothing animates at all, `properties()`'s
// "cleared" shape), and the full group always travels, the same as retail's
// own rebuild always sends it whenever the highest-`Priority` standing
// record is not a pure snare (docs/abilities.md, "What makes a tripped
// creature fall").
//
// When it is true: StatusFlags not yet known to this connection, or known
// and disagreeing, gets the fuller of the two snare shapes, beside
// SnareValue -- the same shape a first send, or a first send since a
// re-open, always got. Only once StatusFlags already agrees does
// SnareValue's own agreement decide between sending it alone and sending
// nothing.
CrowdControlSend decide_crowd_control_send(const CrowdControlShadow& shadow, bool snare_only,
                                            uint8_t status_flags, float snare_value);

// The shadow after a decision was actually sent. StatusFlags moves with
// every shape but `kNothing` -- even `kSnareValueAlone` only happens where
// it already agreed, so recording it again is exact, not an approximation
// -- and SnareValue moves with every shape but `kFull`, which never
// carries it on the wire (`CrowdControlStateCodec::properties`).
CrowdControlShadow shadow_after_send(CrowdControlShadow shadow, CrowdControlSend decision,
                                      uint8_t status_flags, float snare_value);

}  // namespace aoc::net
