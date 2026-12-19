// Holds the bodies moved out of component_block.h.
// The header's own file comment explains the thing.
#include "protocol/emit/component_block.h"

#include <cmath>

namespace aoc::protocol::emit {

void new_actor(BunchWriter& out, const FIntrepidNetworkGUID& actor, uint64_t archetype,
               double x_cm, double y_cm, double z_cm,
               std::optional<std::array<double, 3>> rotation_pyr_deg) {
    write_intrepid_guid(out, actor);
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(archetype));
    write_intrepid_guid(out, FIntrepidNetworkGUID::from_u64(kPersistentLevelGuid));
    out.write_bit(1); // bHasLocation
    out.write_bit(1); // bQuantizeLocation
    FloatingTextCodec::write_quantized_vector(out, x_cm * 10.0, y_cm * 10.0, z_cm * 10.0);
    out.write_bit(rotation_pyr_deg.has_value()); // bHasRotation
    if (rotation_pyr_deg) {
        for (const double degrees : *rotation_pyr_deg) {
            const auto compressed = static_cast<uint16_t>(
                std::llround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) * 65536.0 / 360.0) & 0xFFFF);
            out.write_bit(compressed != 0);
            if (compressed) out.write_uint16(compressed);
        }
    }
    out.write_bit(0); // bHasScale
    out.write_bit(0); // bHasVelocity
}

void append_component_block(BunchWriter& out, const BunchWriter& body, uint64_t guid, bool rep_layout,
                            uint32_t server_id, uint32_t randomizer) {
    out.write_bit(rep_layout); out.write_bit(0); // subobject
    out.write_uint64(guid); out.write_uint32(server_id); out.write_uint32(randomizer);
    out.write_bit(1); // stably named, already exported at bootstrap
    out.write_sip(body.bit_pos());
    out.write_bit_range(body.data(), 0, body.bit_pos());
}

void append_dynamic_component_block(BunchWriter& out, const BunchWriter& body,
                                    const FIntrepidNetworkGUID& guid,
                                    const FIntrepidNetworkGUID& class_guid,
                                    bool rep_layout) {
    out.write_bit(rep_layout); out.write_bit(0); // content follows (or not); not the actor
    out.write_uint64(guid.ObjectId); out.write_uint32(guid.ServerId); out.write_uint32(guid.Randomizer);
    out.write_bit(0); // bStablyNamed = 0: a subobject this bunch creates
    out.write_bit(0); // bDestroyed = 0
    out.write_uint64(class_guid.ObjectId); out.write_uint32(class_guid.ServerId); out.write_uint32(class_guid.Randomizer);
    out.write_bit(1); // the actor is this subobject's outer
    out.write_sip(body.bit_pos());
    out.write_bit_range(body.data(), 0, body.bit_pos());
}

}  // namespace aoc::protocol::emit
