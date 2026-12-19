// Holds the bodies moved out of world_clock_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/world_clock_codec.h"

namespace aoc::protocol::emit {

BunchWriter WorldClockCodec::world_time(double seconds) {
    BunchWriter properties;
    properties.write_bit(0);            // checksums disabled
    properties.write_sip(kWorldTimeHandle);
    properties.write_double(seconds);
    properties.write_sip(0);            // end of the property stream

    BunchWriter out;
    out.write_bit(1); out.write_bit(1); // a rep layout, on the actor
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
