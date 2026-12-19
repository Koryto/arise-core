// read_uint32's two edges: the guard at gm_give_item_codec.h:64 counts the 32
// bits a number needs, and the window at :65 rounds `end` to bytes -- an `end`
// that wraps that addition empties the window and zeroes both counts.
#include "protocol/emit/gm_give_item_codec.h"
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
// assert is a macro, so it reads NDEBUG when <cassert> is included, not when
// it is used: this has to sit between the includes and <cassert>.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace aoc::protocol::emit;

namespace {

// Which refusal a decode of `bytes` cut at `end` raised.  The two messages are
// the two the module can produce here, quoted from the source: the number
// guard in gm_give_item_codec.h:64 and the reader in
// chat_message_codec.h:130.
struct Refusal {
    bool from_number_guard = false;
    bool from_fstring_reader = false;
    std::string text;
};

Refusal decode_refused(const std::vector<uint8_t>& bytes, size_t end) {
    Refusal out;
    try {
        size_t pos = 0;
        (void)GmGiveItemCodec::decode(bytes.data(), end, pos);
    } catch (const std::runtime_error& e) {
        out.from_number_guard = true;
        out.text = e.what();
    } catch (const std::invalid_argument& e) {
        out.from_fstring_reader = true;
        out.text = e.what();
    }
    return out;
}

}  // namespace

int main() {
    // "P1" is a 32 bit length plus 3 bytes (two characters and the NUL) =
    // 56 bits, "Item" is 32 + 5*8 = 72 bits, so stack_count starts at bit
    // 128 of a 128 + 32 + 32 + 32 = 224 bit payload and quality at bit 160.
    const GiveItemRequest sent{"P1", "Item", 7, 100, ""};
    size_t bits = 0;
    const auto bytes = GmGiveItemCodec::encode(sent, &bits);
    assert(bits == 224);

    // Whole payload: the counts come back and every bit is consumed.
    {
        size_t pos = 0;
        const auto whole = GmGiveItemCodec::decode(bytes.data(), bits, pos);
        assert(whole.stack_count == 7 && whole.quality == 100);
        assert(pos == 224);
    }

    // Cut right where stack_count begins: 128 + 32 = 160 > 128, so the number
    // guard refuses -- the FStrings before it all fit inside 128 bits.
    {
        const auto refused = decode_refused(bytes, 128);
        assert(refused.from_number_guard);
        assert(!refused.from_fstring_reader);
        assert(refused.text == "give-item request ends inside a number");
    }

    // One bit short of the 32 the number needs: still the number guard, which
    // is the branch that counts 32, not the length of what arrived.
    {
        const auto refused = decode_refused(bytes, 159);
        assert(refused.from_number_guard);
        assert(!refused.from_fstring_reader);
        assert(refused.text == "give-item request ends inside a number");
    }

    // Exactly 32 bits for stack_count (end == pos + 32 is not "> end", so it is
    // admitted) and none at all for quality: the refusal has moved forward by
    // exactly one field, 160 + 32 = 192 > 160.
    {
        const auto refused = decode_refused(bytes, 160);
        assert(refused.from_number_guard);
        assert(!refused.from_fstring_reader);
        assert(refused.text == "give-item request ends inside a number");
    }

    // One bit short for the second number instead: 160 + 32 = 192 > 191, so the
    // same guard refuses at the second field, with stack_count already read.
    {
        const auto refused = decode_refused(bytes, 191);
        assert(refused.from_number_guard);
        assert(!refused.from_fstring_reader);
        assert(refused.text == "give-item request ends inside a number");
    }

    // Both numbers whole (end == pos + 32 again, at bit 192): the number guard
    // admits them and the trailing FString, which has no bit at all, is what
    // refuses.  This is the boundary of the guard, and it is the last point
    // where a number is still readable.
    {
        const auto refused = decode_refused(bytes, 192);
        assert(!refused.from_number_guard);
        assert(refused.from_fstring_reader);
        assert(refused.text == "Chat parameter truncated");
    }

    // The window of gm_give_item_codec.h:65.  `(end + 7) / 8` is how the bit
    // position `end` becomes the byte count ue5::read_bits is bounded by, and
    // ue5_primitives.h:54 drops every bit whose byte_idx is not below that
    // count.  For an end at which the addition does not wrap, `(end - 7) / 8` is
    // only ever a byte or two smaller, and decode's last field is the
    // variation_name FString, which needs 32 bits of its own after quality, so
    // both numbers finish well inside either window and read the same bits.
    // The addition wrapping is what separates the two roundings, and the widest
    // end that still wraps it is SIZE_MAX: SIZE_MAX + 7 == 2^64 - 1 + 7 == 6,
    // so the window is 0 bytes and not one bit of the counts survives it.
    const size_t wrapped_end = static_cast<size_t>(-1);
    assert((wrapped_end + 7) / 8 == 0);
    {
        // Traced on the real module at end == SIZE_MAX.  The guard at :64
        // admits both counts (64 + 32 and 96 + 32 are not > SIZE_MAX), and
        // ChatMessageCodec::read_fstring rounds `end` the same way
        // (chat_message_codec.h:124), so each of the three FStrings reads a
        // length of 0 out of the empty window and is empty as well.  Five
        // 32 bit lengths, all zero, all consumed: pos 0 -> 32 -> 64 -> 96 ->
        // 128 -> 160, and the request is the default one.
        size_t pos = 0;
        const auto empty = GmGiveItemCodec::decode(bytes.data(), wrapped_end, pos);
        assert(empty.player_name.empty() && empty.item_name.empty());
        assert(empty.stack_count == 0 && empty.quality == 0);
        assert(empty.variation_name.empty());
        assert(pos == 160);
    }

    // What the payload the encoder just wrote holds at the offsets that window
    // would reach if it were not empty: the player name's int32 length 3 at bits
    // 0..31, then 'P', '1', NUL, NUL at bits 32..63 == 0x3150.  A window of
    // (SIZE_MAX - 7) / 8 == 2^61 - 1 bytes spans both, so it hands those two
    // numbers back instead of the zeros asserted above.
    assert(bytes[0] == 0x03);
    assert(bytes[4] == 0x50 && bytes[5] == 0x31);

    std::cout << "test_gm_give_item_codec_edges: ok\n";
    return 0;
}
