// ue5::add_termination (protocol/wire/ue5_primitives.cpp) closes a packet: the termination bit, zero padding to the byte, and the packet's byte length for
// the caller's sendto. ue5::write_bits drops the bits past the buffer but still advances the offset, so a packet written past its buffer came back with a
// length past the buffer as well, and sendto sent the stack bytes beyond it (send_generated_bunch, for a generated_channels.json entry of more than about
// 430 bytes; Hermes' audit, docs/audit-findings-2026-09.md). A packet whose termination bit does not fit is refused: the length is 0 and nothing is written.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/wire/ue5_primitives.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>

int main() {
    // 13 bits written: the termination bit lands on bit 13 (bit 5 of byte 1), the rest of byte 1 is padding.
    {
        uint8_t buf[4] = {};
        assert(ue5::add_termination(buf, sizeof(buf), 13) == 2);
        assert(buf[1] == 0x20);
    }

    // The termination bit is the buffer's last bit: the packet fills it exactly.
    {
        uint8_t buf[4] = {};
        assert(ue5::add_termination(buf, sizeof(buf), 31) == 4);
        assert(buf[3] == 0x80);
    }

    // One bit further, the termination bit has no room: refused, and the buffer is left as it was.
    {
        uint8_t buf[4];
        std::memset(buf, 0xA5, sizeof(buf));
        assert(ue5::add_termination(buf, sizeof(buf), 32) == 0);
        for (uint8_t byte : buf) assert(byte == 0xA5);
    }

    // A payload that overran the buffer by far: still refused, never a length past the buffer.
    {
        uint8_t buf[512] = {};
        assert(ue5::add_termination(buf, sizeof(buf), 600 * 8 + 3) == 0);
    }

    std::cout << "add_termination bounds checks passed\n";
}
