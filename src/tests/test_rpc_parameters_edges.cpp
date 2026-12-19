// The FName leaf's edges: the default FNameValue, the hardcoded packed index,
// the 128-character limit, 8-bit characters, the NUL terminator and the
// trailing int32 number (protocol/emit/rpc_parameters.h).
#include "protocol/emit/rpc_parameters.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <string>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FNameValue;
using aoc::protocol::emit::RpcParameterReader;

int main() {
    // An FNameValue that was never filled in is the FString form: not
    // hardcoded, index 0 (NAME_None), no text, number 0.
    const FNameValue blank;
    assert(!blank.hardcoded);
    assert(blank.hardcoded_index == 0);
    assert(blank.text.empty());
    assert(blank.number == 0);

    // A hardcoded EName is one "packed" bit followed by SerializeIntPacked:
    // 7 value bits per byte, bit 0 of each byte saying "more". Index 128 is
    // the two bytes 0x01 0x02, index 129 the two bytes 0x03 0x02 -- both stop
    // on the second byte, at 1 + 2 * 8 = 17 bits.
    for (uint64_t index : {128ULL, 129ULL}) {
        BunchWriter out;
        out.write_bit(1);
        out.write_sip(index);
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        const FNameValue value = in.fname();
        assert(value.hardcoded);
        assert(value.hardcoded_index == index);
        assert(value.text.empty());
        assert(in.position() == 1 + 2 * 8);
    }

    // The other form: [0 not hardcoded][int32 length including the NUL]
    // [length - 1 characters][NUL][int32 number]. No present bit of its own,
    // so it is 1 + 32 + 6 * 8 + 8 + 32 = 121 bits for "Widget".
    {
        BunchWriter out;
        out.write_fname_string("Widget", 7);
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        const FNameValue value = in.fname();
        assert(!value.hardcoded);
        assert(value.text == "Widget");
        assert(value.text.size() == 6);
        assert(value.number == 7);
        assert(in.position() == 1 + 32 + 6 * 8 + 8 + 32);
    }

    // A character is exactly 8 bits, so it never picks up a ninth bit from
    // the byte after it: "A" is followed by the odd 'C', whose low bit is 1.
    {
        BunchWriter out;
        out.write_fname_string("AC", 0);
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        const FNameValue value = in.fname();
        assert(value.text.size() == 2);
        assert(value.text[0] == 'A');
        assert(value.text[1] == 'C');
        assert(value.number == 0);
        assert(in.position() == 1 + 32 + 2 * 8 + 8 + 32);
    }

    // A name whose terminator byte is not NUL is refused rather than read
    // past, with the number still in the stream.
    {
        BunchWriter out;
        out.write_bit(0);
        out.write_int32(2);      // length including the NUL
        out.write_uint8('x');
        out.write_uint8(0xFF);   // not a terminator
        out.write_int32(0);
        bool refused = false;
        try {
            RpcParameterReader in(out.data(), out.bit_pos(), 0);
            (void)in.fname();
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        assert(refused);
    }

    // kMaxNameChars is 128 characters, so a length of 128 (a 127-character
    // name plus its NUL) is still read, characters and all.
    {
        const std::string name(127, 'x');
        BunchWriter out;
        out.write_fname_string(name, 5);
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        const FNameValue value = in.fname();
        assert(value.text == name);
        assert(value.number == 5);
        assert(in.position() == 1 + 32 + 128 * 8 + 32);
    }

    // One past that: a 128-character name writes a length of 129 and is
    // refused, before a single character is read.
    {
        const std::string name(128, 'x');
        BunchWriter out;
        out.write_fname_string(name, 5);
        bool refused = false;
        try {
            RpcParameterReader in(out.data(), out.bit_pos(), 0);
            (void)in.fname();
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        assert(refused);
    }

    // The number behind an empty name is an int32 of exactly 32 bits, so the
    // leaf that follows it starts 65 bits in, not anywhere else.
    {
        BunchWriter out;
        out.write_fname_string("", 0x0000FFFF);
        out.write_bit(1);        // the leaf right after the number
        RpcParameterReader in(out.data(), out.bit_pos(), 0);
        const FNameValue value = in.fname();
        assert(!value.hardcoded);
        assert(value.text.empty());
        assert(value.number == 0x0000FFFF);
        assert(in.position() == 1 + 32 + 8 + 32);
        assert(in.leaf(1) == 1);
    }

    std::cout << "test_rpc_parameters_edges: ok\n";
    return 0;
}
