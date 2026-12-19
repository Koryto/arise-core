#include "protocol/emit/mount_move_ack_codec.h"

#include "protocol/emit/move_response_codec.h"

namespace aoc::protocol::emit {

BunchWriter MountMoveAckCodec::block(uint32_t timestamp_bits) {
    // The good-move answer, in the one framing every move response has, with
    // the field's index written against the mount class's own cache.
    return MoveResponseCodec::block(MoveResponseCodec::kClientMoveResponsePacked,
                                    MoveResponseCodec::good_move(timestamp_bits), kFieldMax);
}

}  // namespace aoc::protocol::emit
