// Shows that encode_plain's four INT32_MAX guards are independent `||` terms: each field alone over the limit must throw, and each alone exactly at INT32_MAX must encode.
#include "protocol/emit/item_instance_codec.h"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
using namespace aoc::protocol::emit;
// The one exception encode_plain documents for an unsupported wire state.
static const std::string kUnsupported="Unsupported plain item wire state";
// Bit offset of the quantity sip, the only field position that does not depend
// on the values: encode_plain opens with write_bit(1) then write_uint64(item_id).
static const size_t kQuantityAt=1+64;
// Fixed width of everything encode_plain writes except the four sip fields:
// 1 (bIsPlain bit) + 64 (item_id) + 32 (gems count) + 32 (durability)
// + 32 (bIsStolen copy one) + 128 (guid) + 64 (creation_time) + 128 (zero guid)
// + 1 (bIsStolen copy two) + 128 (guid) + 64 (creation_time) + 64 (node guid)
// + 128 (crate guid) + 64 (lock expiration) + 6 (persisted stats count)
// + 32 (cooldowns) + 32 (custom data) + 64 (synchronized_time) = 1064 bits.
static const size_t kFixedBits=1064;
// LSB-first bit reader, mirroring ue5::read_bits in protocol/wire/ue5_primitives.h.
static uint32_t peek(const std::vector<uint8_t>& bytes, size_t bit_off, int count) {
    uint32_t value=0;
    for (int i=0;i<count;++i) {
        const size_t b=bit_off+static_cast<size_t>(i);
        if ((bytes[b/8]>>(b%8))&1u) value|=1u<<i;
    }
    return value;
}
// sip is 7 data bits per byte, low chunk first, bit 0 is the continuation
// flag, so a sip costs 8*ceil(bits(value)/7) bits and its bytes are
// (chunk<<1)|(more?1:0), last byte without the flag.
static size_t sip_bytes(uint64_t value) {
    size_t n=1;
    while (value>0x7F) { value>>=7; ++n; }
    return n;
}
static std::vector<uint8_t> sip_encoding(uint64_t value) {
    std::vector<uint8_t> out;
    for (;;) {
        uint8_t byte=static_cast<uint8_t>((value&0x7F)<<1);
        value>>=7;
        if (value>0) byte|=1;
        out.push_back(byte);
        if (value==0) break;
    }
    return out;
}
static PlainItemWireState base_state() {
    PlainItemWireState item;
    item.instance={"0123456789abcdef1020304050607080",{0x5429e50c59040156ULL,0}};
    item.durability=100;
    item.creation_time=0x0102030405060708ULL;
    item.synchronized_time=12.5;
    return item;
}
static void rejects_unsupported(const PlainItemWireState& state) {
    bool rejected=false;
    std::string message;
    try { (void)ItemInstanceCodec::encode_plain(state); }
    catch (const std::invalid_argument& e) { rejected=true; message=e.what(); }
    assert(rejected);
    assert((message==kUnsupported));
}
int main() {
    // INT32_MAX is the last accepted value for every sip field: the guards are
    // strict `>INT32_MAX`. 0x7FFFFFFF splits into 7-bit chunks
    // 0x7F 0x7F 0x7F 0x7F 0x7, so write_sip emits ceil(31/7)=5 bytes
    // (chunk<<1)|(more?1:0) = 0xFF 0xFF 0xFF 0xFF 0x0E; 0 is one 0x00 byte
    // and 1 is one 0x02 byte. 5+1+1+1 = 8 sip bytes at the quantity limit.
    const uint32_t max_i32=static_cast<uint32_t>(INT32_MAX);
    const uint32_t over_i32=max_i32+1u; // 0x80000000
    {
        const std::vector<uint8_t> max_sip{0xFF,0xFF,0xFF,0xFF,0x0E};
        const std::vector<uint8_t> zero_sip{0x00};
        const std::vector<uint8_t> one_sip{0x02};
        // These three are pure restatements of ue5::write_sip's own loop, so
        // they pin the expected byte stream independently of the module.
        assert((max_sip==sip_encoding(max_i32)));
        assert((zero_sip==sip_encoding(0)));
        assert((one_sip==sip_encoding(1)));
        assert((sip_bytes(max_i32)==5));
        assert((sip_bytes(0)==1));
        assert((sip_bytes(1)==1));
        auto item=base_state();
        item.quantity=max_i32; // quality, enchantment, tempering stay 0
        auto wire=ItemInstanceCodec::encode_plain(item);
        assert(wire.bit_pos()==kFixedBits+8*8);
        assert(wire.byte_size()==(kFixedBits+8*8+7)/8);
        // quality, enchantment and tempering each follow the 5-byte quantity.
        const size_t quality_at=kQuantityAt+8*5;
        const size_t enchant_at=quality_at+8*1;
        const size_t temper_at=enchant_at+8*1;
        for (size_t i=0;i<max_sip.size();++i)
            assert((peek(wire.bytes(),kQuantityAt+8*i,8)==static_cast<uint32_t>(max_sip[i])));
        assert((peek(wire.bytes(),quality_at,8)==0u));
        assert((peek(wire.bytes(),enchant_at,8)==0u));
        assert((peek(wire.bytes(),temper_at,8)==0u));
    }
    // Enchantment and tempering both at the limit: quantity 1 byte, quality
    // 1 byte, then 5 + 5 = 12 sip bytes.
    {
        auto item=base_state();
        item.enchantment=max_i32;
        item.tempering=max_i32;
        auto wire=ItemInstanceCodec::encode_plain(item);
        assert(wire.bit_pos()==kFixedBits+8*12);
        assert(wire.byte_size()==(kFixedBits+8*12+7)/8);
        const size_t quality_at=kQuantityAt+8*1;
        const size_t enchant_at=quality_at+8*1;
        const size_t temper_at=enchant_at+8*5;
        assert((peek(wire.bytes(),kQuantityAt,8)==0x02u));
        assert((peek(wire.bytes(),quality_at,8)==0x00u));
        for (size_t i=0;i<4;++i) {
            assert((peek(wire.bytes(),enchant_at+8*i,8)==0xFFu));
            assert((peek(wire.bytes(),temper_at+8*i,8)==0xFFu));
        }
        assert((peek(wire.bytes(),enchant_at+32,8)==0x0Eu));
        assert((peek(wire.bytes(),temper_at+32,8)==0x0Eu));
    }
    // quality over the limit with quantity in range: quantity>INT32_MAX is
    // false, so the quality term alone must still reject.
    {
        auto item=base_state();
        item.quality=over_i32;
        rejects_unsupported(item);
    }
    // quantity over the limit with quality in range: quality>INT32_MAX is
    // false, so the quantity term alone must still reject.
    {
        auto item=base_state();
        item.quantity=over_i32;
        rejects_unsupported(item);
    }
    // enchantment over the limit with tempering in range.
    {
        auto item=base_state();
        item.enchantment=over_i32;
        rejects_unsupported(item);
    }
    // tempering over the limit with enchantment in range.
    {
        auto item=base_state();
        item.tempering=over_i32;
        rejects_unsupported(item);
    }
    // Highest representable uint32_t is still over the limit.
    {
        auto item=base_state();
        item.quality=0xFFFFFFFFu;
        rejects_unsupported(item);
        auto other=base_state();
        other.enchantment=0xFFFFFFFFu;
        rejects_unsupported(other);
    }
    std::cout<<"test_item_instance_codec_edges: independent INT32_MAX guards on quantity, quality, enchantment and tempering"<<std::endl;
    return 0;
}
