// The edges a capture-blind test cannot see: the running-by-default bit, the
// Cooldowns field number and the bound its width is written against, the three
// independent guards on an ended cooldown, and its delete marker.
#include "protocol/emit/cooldown_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>

using aoc::protocol::emit::AbilityCooldown;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CooldownCodec;

namespace {

// Every fixed width the code writes, decoded by hand from component() and the
// two public entry points rather than from the constants the class publishes:
// the field SerializeInt is read against the confirmed 31, so a codec that
// widened the bound cannot widen this reader with it.
struct Block {
    uint64_t guid = 0;
    uint32_t field = 0;        // which cache field the payload rides on
    size_t   field_bits = 0;   // how many bits that SerializeInt really took
    size_t   fields_bits = 0;  // the packed length of the fields block
    uint64_t payload = 0;      // 1 + the fast array delta's bit count
    uint32_t key = 0;
    uint32_t base = 0;
    uint32_t deleted = 0;
    uint32_t changed = 0;
    size_t   item_at = 0;      // bit offset of the entry's first bit
    size_t   item_bits = 0;
};

Block decode(const BunchWriter& block) {
    const uint8_t* data = block.data();
    const size_t   len  = block.bit_pos() / 8 + 1;
    Block b;
    size_t at = 0;
    ue5::read_bits(data, len, at, 1);            // a custom delta
    ue5::read_bits(data, len, at, 1);            // on a subobject
    b.guid = ue5::read_bits(data, len, at, 64);
    ue5::read_bits(data, len, at, 32);           // two zero net fields
    ue5::read_bits(data, len, at, 32);
    ue5::read_bits(data, len, at, 1);            // stably named
    b.fields_bits = ue5::read_sip(data, len, at);
    size_t probe = at;
    b.field = ue5::read_serialize_int(data, len, probe, 31);
    b.field_bits = probe - at;
    at = probe;
    b.payload  = ue5::read_sip(data, len, at);
    ue5::read_bits(data, len, at, 1);            // the legacy fast array bit
    b.key      = ue5::read_bits(data, len, at, 32);
    b.base     = ue5::read_bits(data, len, at, 32);
    b.deleted  = ue5::read_bits(data, len, at, 32);
    b.changed  = ue5::read_bits(data, len, at, 32);
    b.item_at  = at;
    b.item_bits = block.bit_pos() - at;
    return b;
}

// The header every block carries, straight out of component().
constexpr size_t kPrologueBits = 2 + 64 + 32 + 32 + 1 + 16;   // 147, sip included
// The delta header: array key, the key it chains onto, deleted, changed.
constexpr size_t kDeltaHeaderBits = 128;
// The Cooldowns SerializeInt against 31: masks 1, 2, 4, 8, 16 are written and
// mask 32 would need value 32, which is out of range -- five bits.
constexpr size_t kFieldBits = 5;

}  // namespace

int main() {
    // A cooldown is running unless something says otherwise: line 44 defaults
    // `triggered` to true, "running, rather than merely known about", while
    // the times and the charges start at zero -- the shape the 1523 untriggered
    // entries of the captures decoded to.
    AbilityCooldown plain;
    assert(plain.triggered);
    assert(plain.ability_id == 0 && plain.seconds == 0.0f);
    assert(plain.started == 0.0 && plain.ends == 0.0 && plain.charges == 0);
    plain.ability_id = 0x1122334455667788ULL;

    // `Cooldowns` is field 3 of the component cache, the one below
    // ReplicatedActiveAbilities, and the confirmation writes that field
    // SerializeInt against 31.
    assert(CooldownCodec::kCooldownsField == 3u);
    assert(CooldownCodec::kFieldMax == 31u);

    // A changed entry. Traced by hand, the widths are fixed:
    //   item     32 + 64 + 1 + 32 + 64 + 64 + 32  = 289
    //   delta    128 + 289                        = 417, payload 1 + 417
    //   fields   5 + 16 + 1 + 417                 = 439
    //   out      147 + 439                        = 586
    const BunchWriter changed = CooldownCodec::cooldown(0x2000abc, 900, 77, plain);
    const Block c = decode(changed);
    assert(changed.bit_pos() == 586);
    assert(c.fields_bits == 5 + 16 + 1 + kDeltaHeaderBits + c.item_bits);
    assert(changed.bit_pos() == kPrologueBits + c.fields_bits);
    assert(c.item_bits == 289);
    assert(c.item_at == kPrologueBits + kFieldBits + 16 + 1 + kDeltaHeaderBits);
    assert(c.payload == 418);
    assert(c.field == 3);
    assert(c.field_bits == kFieldBits);
    assert(c.guid == 0x2000abc);
    assert(c.key == 900 && c.base == 899);    // chains onto the key before it
    assert(c.deleted == 0 && c.changed == 1);  // one changed, nothing removed

    // The entry itself, bit for bit, with the default bit still set.
    const uint8_t* cdata = changed.data();
    const size_t   clen  = changed.bit_pos() / 8 + 1;
    size_t at = c.item_at;
    assert(ue5::read_bits(cdata, clen, at, 32) == 77);
    assert(ue5::read_bits(cdata, clen, at, 64) == 0x1122334455667788ULL);
    assert(ue5::read_bits(cdata, clen, at, 1) == 1);   // triggered, the default
    assert(ue5::read_bits(cdata, clen, at, 32) == 0);   // 0.0f
    assert(ue5::read_bits(cdata, clen, at, 64) == 0);   // started
    assert(ue5::read_bits(cdata, clen, at, 64) == 0);   // ends
    assert(ue5::read_bits(cdata, clen, at, 32) == 0);   // charges
    assert(at == changed.bit_pos());

    // The width belongs to the value here, not to the bound. Traced by hand
    // from write_serialize_int: each iteration tests `new_val + mask < max`
    // before writing one bit, so with value 3 the masks 1, 2, 4, 8 and 16 are
    // written and mask 32 stops it under either bound -- 3+32 is past 31 and
    // past 32 alike. Five bits, 1,1,0,0,0, in both cases.
    assert(ue5::serialize_int_bit_count(3, 31) == kFieldBits);
    assert(ue5::serialize_int_bit_count(3, 32) == kFieldBits);
    size_t wide = kPrologueBits;
    assert(ue5::read_serialize_int(cdata, clen, wide, 32) == 3);
    assert(wide == kPrologueBits + kFieldBits);
    // So the bound leaves no trace in the bytes: the 418-bit payload that
    // follows is found again at the same offset, and only the published
    // kFieldMax line 88 reads distinguishes the two bounds.
    size_t slipped = wide;
    assert(ue5::read_sip(cdata, clen, slipped) == c.payload);

    // Clearing that bit moves nothing else: the widths do not depend on the
    // values, so the same length comes out and one bit at +96 differs.
    AbilityCooldown known_only = plain;
    known_only.triggered = false;
    const BunchWriter untriggered =
        CooldownCodec::cooldown(0x2000abc, 900, 77, known_only);
    assert(untriggered.bit_pos() == 586);
    const uint8_t* udata = untriggered.data();
    const size_t   ulen  = untriggered.bit_pos() / 8 + 1;
    assert(ue5::read_bits_at(cdata, clen, c.item_at + 96, 1) == 1);
    assert(ue5::read_bits_at(udata, ulen, c.item_at + 96, 1) == 0);

    // An ended cooldown is the item id alone, deleted, with nothing changed:
    //   item 32, delta 128 + 32 = 160, payload 1 + 160 = 161,
    //   fields 5 + 16 + 1 + 160 = 182, out 147 + 182 = 329
    const BunchWriter ended = CooldownCodec::cooldown_ended(0x2000abc, 901, 77);
    const Block e = decode(ended);
    assert(ended.bit_pos() == 329);
    assert(ended.bit_pos() == kPrologueBits + e.fields_bits);
    assert(e.fields_bits == 5 + 16 + 1 + kDeltaHeaderBits + e.item_bits);
    assert(e.item_bits == 32);
    assert(e.item_at == c.item_at);
    assert(e.payload == 161);
    assert(e.field == 3 && e.field_bits == kFieldBits);
    assert(e.guid == 0x2000abc);
    assert(e.key == 901 && e.base == 900);
    assert(e.deleted == 1);   // the entry removed
    assert(e.changed == 0);   // and nothing changed with it
    size_t eat = e.item_at;
    assert(ue5::read_bits(ended.data(), ended.bit_pos() / 8 + 1, eat, 32) == 77);
    assert(eat == ended.bit_pos());

    auto refuses = [](auto&& build) {
        bool refused = false;
        try { build(); } catch (const std::invalid_argument&) { refused = true; }
        assert(refused);
    };

    // Three separate refusals on line 76, taken one at a time: a zero guid, a
    // zero array key, a zero item id. Any two of them together are refused as
    // well, and so is all three.
    refuses(+[]{ CooldownCodec::cooldown_ended(0, 1, 77); });
    refuses(+[]{ CooldownCodec::cooldown_ended(0x2000abc, 0, 77); });
    refuses(+[]{ CooldownCodec::cooldown_ended(0x2000abc, 1, 0); });
    refuses(+[]{ CooldownCodec::cooldown_ended(0, 0, 77); });
    refuses(+[]{ CooldownCodec::cooldown_ended(0, 1, 0); });
    refuses(+[]{ CooldownCodec::cooldown_ended(0x2000abc, 0, 0); });

    // The one guard the two entry points do not share is the key's own bound,
    // and its edge is the last key the delta can hold: 0x7fffffff goes out as
    // the key and the key before it, 32 bits each.
    const BunchWriter top = CooldownCodec::cooldown(0x2000abc, 0x7fffffffu, 77, plain);
    const Block t = decode(top);
    assert(top.bit_pos() == 586);
    assert(t.key == 0x7fffffffu && t.base == 0x7ffffffeu);
    refuses([&]{ CooldownCodec::cooldown(0x2000abc, 0x80000000u, 77, plain); });

    std::cout << "cooldown codec edges: field " << c.field << " in " << c.field_bits
              << " bits against 31, " << c.item_bits << "-bit changed entry in a "
              << changed.bit_pos() << "-bit block, " << e.item_bits
              << "-bit removal marked deleted " << e.deleted << "\n";
    return 0;
}
