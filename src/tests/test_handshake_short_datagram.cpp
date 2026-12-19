// A handshake needs all 344 fixed fields before the UE5 termination bit.
#include "net/connection/ue5_handshake.h"
#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>

int main() {
    uint8_t buf[44] = {};
    size_t off = 0;
    ue5::write_bits(buf, sizeof(buf), off, 0, 32); // magic header
    ue5::write_bits(buf, sizeof(buf), off, 0, 2);  // session id
    ue5::write_bits(buf, sizeof(buf), off, 0, 3);  // client id
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);  // handshake bit
    ue5::write_bits(buf, sizeof(buf), off, 0, 1);  // restart
    ue5::write_bits(buf, sizeof(buf), off, 0, 8);  // minimum version
    ue5::write_bits(buf, sizeof(buf), off, 0, 8);  // current version
    ue5::write_bits(buf, sizeof(buf), off, ue5_hs::Initial, 8);
    ue5::write_bits(buf, sizeof(buf), off, 0, 8);  // sent count
    ue5::write_bits(buf, sizeof(buf), off, 0, 32); // network version
    ue5::write_bits(buf, sizeof(buf), off, 0, 16); // network features
    ue5::write_bits(buf, sizeof(buf), off, 0, 1);  // secret id
    ue5::write_bits(buf, sizeof(buf), off, 0, 64); // timestamp
    for (int i = 0; i < ue5_hs::COOKIE_SIZE - 1; ++i)
        ue5::write_bits(buf, sizeof(buf), off, 0, 8);
    ue5::write_bits(buf, sizeof(buf), off, 0xa5, 8); // last cookie byte
    assert(off == 344);
    const size_t len = ue5::add_termination(buf, sizeof(buf), off);
    assert(len == 44);

    ue5_hs::HandshakePacket pkt;
    assert(!ue5_hs::parse(buf, 10, pkt)); // truncated after the outer header
    assert(!ue5_hs::parse(buf, 42, pkt)); // incomplete cookie
    assert(!ue5_hs::parse(buf, 43, pkt)); // cookie's final bit cannot be a terminator
    uint8_t game_data[10] = {};
    assert(ue5_hs::parse(game_data, sizeof(game_data), pkt));
    assert(!pkt.is_handshake);
    assert(ue5_hs::parse(buf, len, pkt)); // complete header and termination bit
    assert(pkt.is_handshake);
    // The log paths' cheap test reads the same bit parse() does.
    assert(ue5_hs::is_handshake_datagram(buf, len));
    assert(!ue5_hs::is_handshake_datagram(buf, 4));
    assert(!ue5_hs::is_handshake_datagram(game_data, sizeof(game_data)));
    assert(pkt.packet_type == ue5_hs::Initial);
    assert(pkt.cookie[ue5_hs::COOKIE_SIZE - 1] == 0xa5);
}
