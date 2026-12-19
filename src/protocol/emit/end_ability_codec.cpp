// Holds the bodies moved out of end_ability_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/end_ability_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter EndAbilityCodec::build(const FIntrepidNetworkGUID& component, uint32_t field, int32_t client_instance_id) {
    if (!component.ObjectId) throw std::invalid_argument("An end needs a component");
    BunchWriter parameters;
    // ClientInstanceId, behind the bit that says it was written. The sender
    // leaves a parameter at its default out (docs/rpc-parameter-wire.md), so
    // instance 0 -- a character's first use -- is the one bit 0, and the
    // client reads the default, 0, for it.
    if (client_instance_id != 0) {
        parameters.write_bit(1);
        parameters.write_int32(client_instance_id);
    } else {
        parameters.write_bit(0);
    }

    BunchWriter fields;
    fields.write_serialize_int(field, kFieldMax);
    fields.write_sip(parameters.bit_pos());
    fields.write_bit_range(parameters.data(), 0, parameters.bit_pos());

    BunchWriter out;
    out.write_bit(0);                 // no rep layout: this is a function call
    out.write_bit(0);                 // on a subobject, not the actor
    out.write_uint64(component.ObjectId);
    out.write_uint32(component.ServerId);     // 0 for the character's own component
    out.write_uint32(component.Randomizer);   // likewise
    out.write_bit(1);                 // the component is stably named
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

BunchWriter EndAbilityCodec::build_effect_feedback(const FIntrepidNetworkGUID& component, uint32_t field,
                                                   uint64_t effect_guid, const FIntrepidNetworkGUID& target) {
    if (!component.ObjectId) throw std::invalid_argument("An effect feedback RPC needs a component");
    BunchWriter parameters;
    // Parameter 1: FEffectRecord_EffectGUID (single int64 Id leaf; docs/rpc-parameter-wire.md:10-20).
    if (effect_guid != 0) {
        parameters.write_bit(1);
        parameters.write_uint64(effect_guid);
    } else {
        parameters.write_bit(0);
    }
    // Parameter 2: const AActor* Target (128-bit FIntrepidNetworkGUID when non-null).
    if (target.ObjectId != 0) {
        parameters.write_bit(1);
        parameters.write_uint64(target.ObjectId);
        parameters.write_uint32(target.ServerId);
        parameters.write_uint32(target.Randomizer);
    } else {
        parameters.write_bit(0);
    }

    BunchWriter fields;
    fields.write_serialize_int(field, kFieldMax);
    fields.write_sip(parameters.bit_pos());
    fields.write_bit_range(parameters.data(), 0, parameters.bit_pos());

    BunchWriter out;
    out.write_bit(0);                 // no rep layout: function call
    out.write_bit(0);                 // subobject
    out.write_uint64(component.ObjectId);
    out.write_uint32(component.ServerId);
    out.write_uint32(component.Randomizer);
    out.write_bit(1);                 // stably named
    out.write_sip(fields.bit_pos());
    out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}

}  // namespace aoc::protocol::emit
