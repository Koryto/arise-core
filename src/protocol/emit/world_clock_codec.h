#pragma once
// The clock the server and the client agree on.
//
// `AGameStateBase::GetServerWorldTimeSeconds()` is what the client measures a
// cooldown against, and it is the client's own world time plus a delta it
// works out from `ReplicatedWorldTimeSeconds`. A server that never sends that
// leaves the delta at zero -- read live from the running client, both the
// float and the double and the delta all 0.000 -- so every absolute time the
// server states is meaningless to it, and a cooldown's end lands wherever the
// client happens to have been running.
//
// ## The handle
//
// Counting the game state's `ClassReps` puts
// `ReplicatedWorldTimeSecondsDouble` eighteenth, and that is not the handle:
// retail sends it on **23**, measured. Searching the captures for a
// rep-layout property carrying a plausible world time finds handle 23 with
// 12303 sends, and over fourteen seconds of one capture its value advances
// 14.074 -- a ratio of 0.9998 to the wall clock, which no other candidate
// comes near.
//
// The block is 81 bits and nothing else:
//
//     [bit 0 checksums disabled][sip 23][double][sip 0 end of stream]
//
// Retail sends it about twelve times a second, far above the one a second
// stock UE uses; this follows that rather than guessing a slower one, since
// it costs ten bytes a send. It goes out unreliably, as retail's 12 Hz
// streams do (`CharacterReplicationCodec::unreliable_bunch`): sent reliably
// at this rate it was most of what the server had to send again after any
// lost packet, twelve bunches a second queued behind the first loss
// (docs/wire-format.md section 18, 2026-09-16).
#include "protocol/emit/bunch_writer.h"
#include <cstdint>

namespace aoc::protocol::emit {

class WorldClockCodec {
public:
    // `ReplicatedWorldTimeSecondsDouble`, measured rather than counted.
    static constexpr uint32_t kWorldTimeHandle = 23;

    /// The game state's property block. It goes on the game state's own
    /// channel, which this server opens at bootstrap as 23 -- the same number
    /// as the handle, by coincidence and not by connection.
    static BunchWriter world_time(double seconds);
};
}
