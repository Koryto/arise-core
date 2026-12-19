#pragma once
// How fast the client's game clock runs: AAoCGameStateBase GameTimeScalar and GameTimeNightAccelerationScalar
// (docs/time-of-day.md).
//
// Both are replicated floats with a RepNotify that copies them into the game instance, whose per-frame tick
// advances the game clock -- the one the sky reads its hour from -- by dt x GameTimeScalar, times the night factor
// from 18:00 to 06:00. A scalar of 0 holds the sky still; the synchronized clock, which cooldowns, processing and
// gathering read, runs on regardless.
//
// ## The handles
//
// `design generator handles` puts them at **28** and **29**, calibrated on
// ReplicatedWorldTimeSecondsDouble's measured 23. Retail's GameState open carries the first:
// captures.zip unstuck_death_dying/aoc_tank_dying_20260203_172417.pcap pkt 2902, channel 175, from bit 208 of the
// actor block
//
//     [sip 23][f64 253938.997][sip 28][f32 0x40C00000 = 6.0][sip 30 ...]
//
// and leaves out 29, whose 1.5 is what the GameState's constructor already holds. The floats are their raw 32
// bits. Not to be confused with NodeTableCodec's field records 28/29 on the same channel: those are ClassNetCache
// field indices, after the property stream, not handles in it.
//
// ## A first 0.0 does nothing
//
// The RepNotify is OnChanged, and the GameState's GameTimeScalar starts at 0.0 (never written by its constructor,
// and Transient). A 0.0 sent first is therefore no change and fires nothing; a freeze goes as the speed first and
// the 0.0 in a later bunch (world/world_time.h, next_scalar_send). The same holds for the night factor's 1.5. And
// the game instance the OnReps write outlives the GameState, so after a relog its copies are whatever an earlier
// session left: every open states both, the 1.5 by way of 2.5 (HeldScalars).
#include "protocol/emit/bunch_writer.h"
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class GameTimeCodec {
public:
    static constexpr uint32_t kGameTimeScalarHandle = 28;
    static constexpr uint32_t kNightScalarHandle = 29;

    /// The game state's property block with either or both: [1 rep layout][1 actor][sip bits]
    /// [0 checksums][sip 28][f32]([sip 29][f32])[sip 0]. Handles ascend. Refuses an empty one, a negative value or
    /// a value that is not a number.
    static BunchWriter scalars(std::optional<float> scalar, std::optional<float> night);
};
}
