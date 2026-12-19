#include "util/host_port.h"

#include <charconv>
#include <string>
#include <system_error>

namespace aoc::util {

std::optional<HostPort> parse_host_port(std::string_view target, std::uint16_t default_port) {
    HostPort out;
    const auto colon = target.rfind(':');
    out.host = std::string(target.substr(0, colon));           // npos: the whole text
    out.port = default_port;
    if (colon != std::string_view::npos) {
        const auto port = parse_port(target.substr(colon + 1));
        if (!port) return std::nullopt;
        out.port = *port;
    }
    if (out.host.empty()) return std::nullopt;
    return out;
}

std::optional<std::uint16_t> port_number(long long value) {
    if (value < 1 || value > 65535) return std::nullopt;
    return static_cast<std::uint16_t>(value);
}

std::optional<std::uint16_t> parse_port(std::string_view text) {
    if (text.empty()) return std::nullopt;
    long long value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return port_number(value);
}

}  // namespace aoc::util
