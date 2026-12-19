#pragma once
// A ridden mount's moves, answered on the mount (docs/mounts.md, "The
// mount's moves are answered on the mount").
//
// A player on a mount steers it: the client's movement component predicts
// every move the mount makes, keeps each one as a saved move and sends it on
// the mount's own channel, and it lets a saved move go only when the server
// answers that move on that actor. Unanswered, they pile up. At 96 the client
// logs "CreateSavedMove: Hit limit of 96 saved moves (timing out or very bad
// ping?)" and throws them all away. That happened every six to seven seconds
// of both flights on 2026-09-27, from seven seconds after the summon until
// the ride ended. This server read each of those moves and answered it on
// the rider's own pawn channel, where the timestamp names no move of the
// character's.
//
// Retail answers them on the mount. In pcaps/captures.zip
// (captures/movement_mounts), every answer to a mount's move goes out on
// that mount's channel -- 155 good-move answers and 2 corrections over
// channels 39, 31, 12 and 7, each naming a move sent on the same channel --
// and the rider's channel 9 answers only the character's own moves. Each one
// is ACharacter's `ClientMoveResponsePacked`, the unreliable field
// `MoveResponseCodec` sends the character's corrections with, here with
// bAckGoodMove set. The content block is 66 bits:
//
//   [0 no rep layout][1 the channel's actor][SIP 56]
//   [field 35: six bits][SIP 42][1 written][SIP 33][1 bAckGoodMove][TimeStamp]
//
// The six bits come from the mount's class net cache. Read out of the shipped
// paks with tools/pak, 146 of design/mount-classes.json's 149 classes come
// down from `ABaseCharacter` (the other three are ships), and no Blueprint on
// any of those chains adds a replicated property or a net function. The
// Gryphon's chain, for one, is Mount_Flying_Gryphon_5_Armored_C,
// Mount_Flying_Base_C and Mount_Base_C. So a mount's cache is
// ABaseCharacter's own, and it ends at 84: ACharacter's net functions end at
// 44, then come ABaseCharacter's 8 replicated properties (45..52, the SDK
// dump) and its 31 net functions (53..83). Three of those 31 are seen on the
// wire: 76, 77 and 78 (docs/moving-a-player.md). Against 84 the client
// writes ServerMovePacked (44) in six bits, which every move of both live
// rides and of retail's four mounts carries, and ClientMoveResponsePacked
// (35) in six, as retail's answers do. Any bound from 36 to 99 gives the
// same six bits, so it does not matter whether the client counts 84 or 85.
// The pawn's 198 puts 35 in eight bits, which a mount cannot read.
#include "protocol/emit/bunch_writer.h"

#include <cstdint>

namespace aoc::protocol::emit {

class MountMoveAckCodec {
public:
    /// The mount's class net cache bound, ABaseCharacter's (above).
    static constexpr uint32_t kFieldMax = 84;

    /// The good-move answer to the move stamped `timestamp_bits` (the
    /// move's own float, as its bits): the content block for the mount's
    /// channel, sent unreliably as retail sends it.
    static BunchWriter block(uint32_t timestamp_bits);
};

}  // namespace aoc::protocol::emit
