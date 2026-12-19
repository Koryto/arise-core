// Holds the bodies moved out of game_time_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/game_time_codec.h"

#include <cmath>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter GameTimeCodec::scalars(std::optional<float> scalar, std::optional<float> night) {
    if (!scalar && !night) throw std::invalid_argument("A game time bunch needs a scalar to carry");
    for (const auto& value : {scalar, night})
        if (value && !(std::isfinite(*value) && *value >= 0.0f))
            throw std::invalid_argument("A game time scalar is a finite number, 0 or more");

    BunchWriter properties;
    properties.write_bit(0);            // checksums disabled
    if (scalar) {
        properties.write_sip(kGameTimeScalarHandle);
        properties.write_float(*scalar);
    }
    if (night) {
        properties.write_sip(kNightScalarHandle);
        properties.write_float(*night);
    }
    properties.write_sip(0);            // end of the property stream

    BunchWriter out;
    out.write_bit(1); out.write_bit(1); // a rep layout, on the actor
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
