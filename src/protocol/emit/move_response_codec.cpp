// Holds the bodies moved out of move_response_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/move_response_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter MoveResponseCodec::response(const Correction& correction) {
    if (correction.movement_mode != kMoveNone && correction.movement_mode != kMoveFalling &&
        correction.movement_mode != kMoveFlying)
        throw std::invalid_argument("a correction is sent in MOVE_None, MOVE_Falling or MOVE_Flying only");
    BunchWriter out;
    out.write_bit(0);                                    // bAckGoodMove: a correction
    out.write_uint32(correction.timestamp_bits);         // TimeStamp
    out.write_bit(0);                                    // bHasBase
    out.write_bit(correction.yaw_deg.has_value());       // bHasRotation
    out.write_bit(0);                                    // bRootMotionMontageCorrection
    out.write_bit(0);                                    // bRootMotionSourceCorrection
    for (const double axis : correction.location) out.write_double(axis);   // NewLoc
    for (const double axis : correction.velocity) out.write_double(axis);   // NewVel
    out.write_bit(0);                                    // the gravity direction: (0, 0, -1)
    if (correction.yaw_deg) {                            // NewRot: pitch, yaw, roll
        const auto yaw = compress_axis(*correction.yaw_deg);
        out.write_bit(0);
        out.write_bit(yaw != 0);
        if (yaw) out.write_uint16(yaw);
        out.write_bit(0);
    }
    out.write_bit(0);                                    // NewBase: none
    out.write_bit(0);                                    // NewBaseBoneName: none
    out.write_bit(1);                                    // MovementMode is not Walking
    out.write_uint8(correction.movement_mode);
    out.write_bit(0);                                    // bBaseRelativePosition
    out.write_bit(0);                                    // the struct's next flag
    return out;
}

BunchWriter MoveResponseCodec::parameters(const Correction& correction) {
    return parameters(response(correction));
}

}  // namespace aoc::protocol::emit
