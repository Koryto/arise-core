// Holds the bodies moved out of intrepid_netguid.h.
// The header's own file comment explains the thing.
#include "protocol/emit/intrepid_netguid.h"

namespace aoc { namespace protocol { namespace emit {

FIntrepidNetworkGUID FIntrepidNetworkGUID::from_u64(uint64_t obj) {
    FIntrepidNetworkGUID g;
    g.ObjectId = obj;
    return g;
}

void write_intrepid_guid(BunchWriter& bw, const FIntrepidNetworkGUID& g) {
    // Split uint64 ObjectId into low/high 32-bit halves (matches the 4-DWORD
    // read order in client_routine — decomp shows it reads 4 consecutive DWORDs).
    const uint32_t obj_lo = static_cast<uint32_t>(g.ObjectId);
    const uint32_t obj_hi = static_cast<uint32_t>(g.ObjectId >> 32);
    bw.write_uint32(obj_lo);
    bw.write_uint32(obj_hi);
    bw.write_uint32(g.ServerId);
    bw.write_uint32(g.Randomizer);
}

FIntrepidNetworkGUID read_intrepid_guid(const uint8_t* data, size_t buf_len,
                                        size_t& pos) {
    FIntrepidNetworkGUID g;
    const uint32_t obj_lo = static_cast<uint32_t>(
        ::ue5::read_bits(data, buf_len, pos, 32));
    const uint32_t obj_hi = static_cast<uint32_t>(
        ::ue5::read_bits(data, buf_len, pos, 32));
    g.ObjectId  = static_cast<uint64_t>(obj_lo) |
                  (static_cast<uint64_t>(obj_hi) << 32);
    g.ServerId  = static_cast<uint32_t>(
        ::ue5::read_bits(data, buf_len, pos, 32));
    g.Randomizer = static_cast<uint32_t>(
        ::ue5::read_bits(data, buf_len, pos, 32));
    return g;
}

BunchWriter write_subobject_rep_layout_block(const FIntrepidNetworkGUID& component,
                                             const BunchWriter& properties) {
    BunchWriter out;
    out.write_bit(1);  // a rep layout stream
    out.write_bit(0);  // addressed to a subobject
    write_intrepid_guid(out, component);
    out.write_bit(1);  // stably named
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
    return out;
}

}}} // namespace aoc::protocol::emit
