#pragma once

// "host:port", as the relay target arrives (net/game_server/game_server_relay.inl): from --udp-proxy, or at runtime from the XClient service's relay
// callback (main.cpp).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::util {

struct HostPort {
    std::string   host;
    std::uint16_t port = 0;
};

// Splits `target` at its last ':'; without one the whole text is the host and the port is `default_port`. A port that is
// not a whole number from 1 to 65535 (std::stoi threw on text and took 70000), or an empty host, gives nullopt.
std::optional<HostPort> parse_host_port(std::string_view target, std::uint16_t default_port);

// A port number as a config file gives it (tether_server's config/server.json): 1 to 65535, else nullopt.
std::optional<std::uint16_t> port_number(long long value);

// A port written as plain digits (tether_server's own CLI argument): the whole text must be digits and in range;
// "12x" or "" give nullopt (std::stoi took "12x" as 12).
std::optional<std::uint16_t> parse_port(std::string_view text);

}  // namespace aoc::util
