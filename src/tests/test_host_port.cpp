// aoc::util::parse_host_port (util/host_port.h) reads the relay target, "host:port", which GameServer::resolve_relay_target hands to getaddrinfo. The
// target reaches it at runtime from the XClient service's relay callback, so its port is not ours to trust: std::stoi threw on a port that is not a number
// (out of the callback's thread, which ends the server) and took 70000 or "12x" as a port (Hermes' audit, game_server_relay.inl:34, five rounds;
// docs/audit-findings-2026-09.md). A port is a whole number from 1 to 65535 and the host is not empty; anything else is refused.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/host_port.h"

#include <cassert>
#include <iostream>
#include <optional>

using aoc::util::parse_host_port;

int main() {
    // host:port, and a host alone takes the default port.
    {
        const auto t = parse_host_port("10.0.0.5:7777", 7229);
        assert(t && t->host == "10.0.0.5" && t->port == 7777);
        const auto u = parse_host_port("game.example", 7229);
        assert(u && u->host == "game.example" && u->port == 7229);
        const auto edge = parse_host_port("game.example:65535", 7229);
        assert(edge && edge->port == 65535);
        const auto one = parse_host_port("game.example:1", 7229);
        assert(one && one->port == 1);
    }

    // A port that is not a number, or not all of one, or out of range, is refused.
    assert(!parse_host_port("game.example:abc", 7229));
    assert(!parse_host_port("game.example:", 7229));
    assert(!parse_host_port("game.example:12x", 7229));
    assert(!parse_host_port("game.example: 80", 7229));
    assert(!parse_host_port("game.example:-5", 7229));
    assert(!parse_host_port("game.example:0", 7229));
    assert(!parse_host_port("game.example:70000", 7229));
    assert(!parse_host_port("game.example:99999999999", 7229));

    // A port number from a config file: tether_server's config/server.json narrowed its two ports to 16 bits unchecked, so 70000 bound
    // port 4464 and -1 bound 65535 (Hermes' audit, tether_server_main.cpp:113, nineteen rounds).
    assert(aoc::util::port_number(19021) == 19021);
    assert(aoc::util::port_number(1) == 1);
    assert(aoc::util::port_number(65535) == 65535);
    assert(!aoc::util::port_number(0));
    assert(!aoc::util::port_number(-1));
    assert(!aoc::util::port_number(70000));
    assert(!aoc::util::port_number(4294967296LL + 443));

    // A CLI port argument (tether_server's own argv[1]): the whole text must be digits and in range; "12x" is
    // refused, not truncated to 12 (Hermes' /review, 2026-10-01: std::stoi used to do exactly that).
    assert(aoc::util::parse_port("19021") == 19021);
    assert(aoc::util::parse_port("1") == 1);
    assert(aoc::util::parse_port("65535") == 65535);
    assert(!aoc::util::parse_port("12x"));
    assert(!aoc::util::parse_port(""));
    assert(!aoc::util::parse_port("0"));
    assert(!aoc::util::parse_port("70000"));
    assert(!aoc::util::parse_port("-5"));

    // So is a target with no host.
    assert(!parse_host_port(":7777", 7229));
    assert(!parse_host_port("", 7229));

    std::cout << "host:port checks passed\n";
}
