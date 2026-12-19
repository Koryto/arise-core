// read_interact's length guards at the exact bit each turns over: `end` when the payload starts past `bits`, and the counter-present (129/130) and counter (144/146) and ZoneID (162/163) guards.
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace aoc::protocol::emit;

namespace {

/// A zeroed bit buffer with eight bytes of slack past `n_bits`, so every read the
/// module performs is inside `data_len` and returns the bit that was put there.
std::vector<uint8_t> zeroed(size_t n_bits) {
    return std::vector<uint8_t>((n_bits + 7) / 8 + 8, 0);
}

void put_bits(std::vector<uint8_t>& buf, size_t bit_off, uint64_t value, int count) {
    ue5::write_bits(buf.data(), buf.size(), bit_off, value, count);
}

}  // namespace

int main() {
    // ---- `end` is `position + bits`, and the payload is read from `position` ----
    // 78's own writer, asked for the Interactable / Counter / ZoneID the module's
    // comment puts on capture 239 frame 43 and on the tank's frame 461 --
    // "4472/13/941523549" for the GUID, counter 13, zone id 2 -- writes
    // 1 + 128 + 1 + 16 + 1 + 16 = 163 bits. Those 163 bits are laid down 200 bits
    // into a buffer, so `position` (200) is greater than `bits` (163) and `end` is
    // what the decode of the remaining 163 bits is measured against.
    {
        HomeAttunementCodec::InteractRequest request;
        request.interactable = FIntrepidNetworkGUID{4472, 13, 941523549u};
        request.counter = 13;
        request.zone_id = static_cast<uint16_t>(2);
        const auto payload = HomeAttunementCodec::interact_parameters(request);
        assert(payload.bit_pos() == 163);

        BunchWriter padded;
        for (int i = 0; i < 200; ++i) padded.write_bit(0);  // nothing before the payload
        padded.write_bit_range(payload.data(), 0, payload.bit_pos());
        assert(padded.bit_pos() == 363);
        assert(padded.byte_size() == 46);  // ceil(363 / 8)

        // end = 200 + 163 = 363. Every guard is checked with the real operator at
        // the bit where it turns over: 201 > 363 is false so the Interactable-present
        // bit (1) is read and pos becomes 201; 201 + 128 = 329 > 363 is false so the
        // GUID is taken and pos becomes 329; 330 > 363 is false so the
        // Counter-present bit (1) is read and pos becomes 330; 330 + 16 = 346 > 363
        // is false so 13 is taken and pos becomes 346; 347 > 363 is false so the
        // ZoneID-present bit (1) is read and pos becomes 347; 347 + 16 = 363 > 363
        // is false -- exactly on the boundary, one bit shorter would refuse -- so
        // 2 is taken and all three parameters come back.
        const auto read =
            HomeAttunementCodec::read_interact(padded.data(), padded.byte_size(), 200, 163);
        assert(read);
        assert(read->interactable.ObjectId == 4472);
        assert(read->interactable.ServerId == 13);
        assert(read->interactable.Randomizer == 941523549u);
        assert(read->counter == 13);
        assert(read->zone_id && *read->zone_id == 2);

        // The rebuilt parameters are the same 163 bits again, one value of the
        // ZoneID shifted by one (2 -> 1) and nothing else.
        HomeAttunementCodec::InteractRequest other = request;
        other.zone_id = static_cast<uint16_t>(1);
        const auto other_payload = HomeAttunementCodec::interact_parameters(other);
        BunchWriter other_padded;
        for (int i = 0; i < 200; ++i) other_padded.write_bit(0);
        other_padded.write_bit_range(other_payload.data(), 0, other_payload.bit_pos());
        const auto other_read =
            HomeAttunementCodec::read_interact(other_padded.data(), other_padded.byte_size(), 200, 163);
        assert(other_read);
        assert(other_read->counter == 13);
        assert(other_read->zone_id && *other_read->zone_id == 1);
    }

    // ---- The counter-present bit's guard: 129 bits, then 130 -----------------
    // One bit for the Interactable and 128 for the GUID is 129 parameter bits; the
    // counter's own present bit is the 130th, so a payload that stops at 129 has no
    // bit left to read it from.
    {
        auto buf = zeroed(160);
        put_bits(buf, 0, 1, 1);  // Interactable present; the GUID's 128 bits stay 0

        // end = 129: the GUID ends at pos 129 and 129 + 1 = 130 > 129, so the one
        // bit the counter-present read wants is past the payload and there is
        // nothing to return.
        assert(!HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 129));

        // end = 130: that bit is now inside the payload. It is 0 -- no Counter was
        // written -- so the request comes back with the default counter 0 and no
        // ZoneID, and 130 + 1 = 131 > 130 stops before the ZoneID's present bit.
        const auto read = HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 130);
        assert(read);
        assert(read->interactable.ObjectId == 0);
        assert(read->interactable.ServerId == 0);
        assert(read->interactable.Randomizer == 0);
        assert(read->counter == 0);
        assert(!read->zone_id);
    }

    // ---- The counter's own 16-bit guard: 144 bits, then 146 ------------------
    // Same layout with the counter-present bit set: 129 + 1 = 130 leaves the 16
    // counter bits at 130..145, so 146 is the shortest payload that carries one.
    {
        auto buf = zeroed(160);
        put_bits(buf, 0, 1, 1);     // Interactable present
        put_bits(buf, 129, 1, 1);   // Counter present
        put_bits(buf, 130, 0x2A2B, 16);  // Counter 0x2A2B = 10795, 130..145

        // end = 144: pos is 130 and 130 + 16 = 146 > 144 is one bit short of the
        // counter, so the request cannot be answered.
        assert(!HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 144));

        // end = 146: 146 > 146 is false, the counter is read whole from 130..145
        // (0x2A2B), and pos is then 146, so 146 + 1 = 147 > 146 stops before the
        // ZoneID's present bit -- the counter comes back, the ZoneID does not.
        const auto read = HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 146);
        assert(read);
        assert(read->interactable.ObjectId == 0);
        assert(read->counter == 10795);
        assert(!read->zone_id);

        // And one bit more, with the ZoneID's present bit set at 146 and its 16
        // bits at 147..162.
        put_bits(buf, 146, 1, 1);
        put_bits(buf, 147, 0xBEEF, 16);

        // end = 162: the present bit is inside the payload (147 <= 162) and is
        // read, pos becomes 147, and 147 + 16 = 163 > 162 -- one bit short of the
        // ZoneID -- so the request is refused. This is the exact turn-over of that
        // guard: 161 leaves the present bit itself outside the payload, 163 takes
        // the ZoneID whole.
        assert(!HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 162));

        // end = 163: 163 > 163 is false, so all three parameters come back -- the
        // counter 0x2A2B from 130..145 and the ZoneID 0xBEEF from 147..162.
        const auto full = HomeAttunementCodec::read_interact(buf.data(), buf.size(), 0, 163);
        assert(full);
        assert(full->counter == 10795);
        assert(full->zone_id && *full->zone_id == 0xBEEF);
    }

    std::cout << "read_interact: end is position + bits, and the counter-present "
                 "and counter guards turn over at 130 and 146 parameter bits\n";
    return 0;
}
