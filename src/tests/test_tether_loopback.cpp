// The tether answers this machine only (services/tether/tether_service.h `is_loopback_peer`, docs/tether-distribution.md):
// it is bound on 127.0.0.1, and a datagram whose sender is not 127.0.0.0/8 is dropped. Before, it was bound on
// INADDR_ANY with SO_REUSEADDR and answered the network, the session's game token included.
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>

#include "services/tether/tether_service.h"

namespace {

sockaddr_in peer(uint32_t host_order_ip) {
    sockaddr_in p{};
    p.sin_family = AF_INET;
    p.sin_port = htons(50000);
    p.sin_addr.s_addr = htonl(host_order_ip);
    return p;
}

}  // namespace

int main() {
    assert(tether::is_loopback_peer(peer(0x7F000001)));   // 127.0.0.1
    assert(tether::is_loopback_peer(peer(0x7F050505)));   // 127.5.5.5, still this machine
    assert(!tether::is_loopback_peer(peer(0xC0000247)));  // 192.0.2.71 (RFC 5737)
    assert(!tether::is_loopback_peer(peer(0x00000000)));  // 0.0.0.0
    assert(!tether::is_loopback_peer(peer(0x80000001)));  // 128.0.0.1
    sockaddr_in v6{};
    v6.sin_family = AF_INET6;
    assert(!tether::is_loopback_peer(v6));
    std::cout << "A sender off this machine is not the tether's\n";

    // It still starts and stops on a loopback port the system picks (the bind address itself is not exposed; the
    // receive check above is what drops a stranger even where a socket could be reached).
    TetherServiceImpl service;
    assert(service.start(0));
    assert(service.port() != 0);
    service.stop();
    std::cout << "The tether starts on a loopback port and stops\n";
    std::cout << "ok\n";
    return 0;
}
