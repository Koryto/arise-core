#pragma once
// ============================================================================
//  features/caravans/net/caravan_util.h
//
//  The small helpers the caravans' net files each kept a copy of: a span of seconds as the steady clock's duration and the seconds between two instants, a yaw as [0, 360) and a place as the log prints it.
// ============================================================================
#include <array>
#include <chrono>
#include <string>

namespace aoc::net::caravan_util {

/// `seconds` as a steady-clock duration: a timer's due time is `now + seconds_of(kSeconds)`.
std::chrono::steady_clock::duration seconds_of(double seconds);

/// Seconds from `from` to `to` (negative when `to` is earlier), to a tenth in the log.
double seconds_between(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to);

/// `degrees` as a yaw in [0, 360), whatever turn it is given as.
double wrapped_degrees(double degrees);

/// A place as the log prints it: "(x, y, z)", in whole centimetres.
std::string place_of(const std::array<double, 3>& at);

}  // namespace aoc::net::caravan_util
