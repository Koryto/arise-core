// Holds the bodies moved out of ability_trigger_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/ability_trigger_codec.h"
#include "protocol/emit/trigger_aim_parser.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aoc::protocol::emit {

void AbilityTriggerCodec::read_targets(const uint8_t* data, size_t data_len,
                                       size_t position, size_t tail, AbilityTrigger& into) {
        // ServerTriggerAbility parameters after AnimationIndex
        // (client type layout;
        // FRepLayout::ReceivePropertiesForRPC protocol-ref / protocol-ref,
        // docs/rpc-parameter-wire.md:10-16; verified bit-for-bit against
        // captured MagmaField, Tank_Wall, and caravan triggers):
        //   FVector2D InputVector                : [1 written][2x double (128 bits)]
        //   bool bPvPForceFlag                   : [1 bit value, no written bit]
        //   TArray<UPrimitiveComponent*> Targets : [1 written][u16 count][count x 128-bit FIntrepidNetworkGUID]
        const size_t safe_tail = std::min(tail, data_len * 8);
        if (position >= safe_tail) return;
        if (ue5::read_bits(data, data_len, position, 1) != 0) {
            if (position + 128 > safe_tail) return;
            position += 128;
        }
        if (position >= safe_tail) return;
        into.pvp_force_flag = ue5::read_bits(data, data_len, position, 1) != 0;  // bPvPForceFlag
        if (position >= safe_tail) return;
        if (ue5::read_bits(data, data_len, position, 1) == 0) return;  // Targets omitted
        if (position + 16 > safe_tail) return;
        const uint16_t count = static_cast<uint16_t>(ue5::read_bits(data, data_len, position, 16));
        if (static_cast<size_t>(count) > (safe_tail - position) / 128) return;
        into.targets.reserve(count);
        for (uint16_t i = 0; i < count; ++i)
            into.targets.push_back(read_intrepid_guid(data, data_len, position));
}

void AbilityTriggerCodec::aim_at(const uint8_t* data, size_t data_len, size_t payload_start,
                                 size_t payload_bits, AbilityTrigger& into) {
        if (const auto point = TriggerAimParser::parse(data, data_len, payload_start, payload_bits)) {
            into.has_location = true;
            into.x = point->x;
            into.y = point->y;
            into.z = point->z;
        }
}

double AbilityTriggerCodec::as_double(const uint8_t* data, size_t data_len, size_t& position) {
        const uint64_t raw = ue5::read_bits(data, data_len, position, 64);
        double value = 0;
        std::memcpy(&value, &raw, sizeof(value));
        return value;
}

}  // namespace aoc::protocol::emit
