#pragma once
// The window that keeps a native world tick's opens from adding to the pile
// the client cannot keep up with while it stalls in world streaming.
//
// The client's own FNetPacketNotify ack history holds only 256 packets
// before AckedSeq (`ReliableResend::kHistoryBits`, reliable_resend.h:93-98;
// docs/wire-format.md:790-812); once more than that many of our packets are
// unacknowledged, it treats the rest as lost outright. That is what actually
// happened at world entry and after a teleport, live 2026-09-26
// (docs/open-defects.md "Outgoing bursts overflow the client"): the client
// froze a frame for close to two seconds while the server kept sending, and
// came back having overflowed its history -- not a socket drained too
// slowly, which was the first guess. The replay loop already keeps its own
// send-ahead under a window of 200, below that 256
// (game_server_replay.inl:695-715, `MAX_WINDOW`); this is the same guard for
// the native world ticks, which had none.
#include "net/connection/reliable_resend.h"

#include <cstdint>

namespace aoc::net {

// Half the client's 256-packet ack history (`ReliableResend::kHistoryBits`,
// reliable_resend.h:93-98) -- room enough that the pawn updates, keepalives,
// RPC replies, combat bunches and resends this guard never holds back still
// fit under the client's own 256 before a native tick's opens alone could
// fill it. Signed to match `ReliableResend::difference`'s return type.
inline constexpr int32_t kWorldTrafficWindow = static_cast<int32_t>(ReliableResend::kHistoryBits / 2);

// Whether a connection has room for another native-world-tick open or
// update: the gap between the packet sequence about to be sent (`out_seq`)
// and the newest one the client has acknowledged (`out_ack_seq`) is under
// `kWorldTrafficWindow`. Reuses `ReliableResend::difference` for the 14-bit
// sequence wrap rather than reimplementing it.
bool world_traffic_has_room(uint16_t out_seq, uint16_t out_ack_seq);

}  // namespace aoc::net
