// The bodies of caravan_util.h.
#include "features/caravans/net/caravan_util.h"

#include <fmt/format.h>

#include <cmath>

namespace aoc::net::caravan_util {

std::chrono::steady_clock::duration seconds_of(double seconds) {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

double seconds_between(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
    return std::chrono::duration<double>(to - from).count();
}

double wrapped_degrees(double degrees) { return std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0); }

std::string place_of(const std::array<double, 3>& at) { return fmt::format("({:.0f}, {:.0f}, {:.0f})", at[0], at[1], at[2]); }

}  // namespace aoc::net::caravan_util
