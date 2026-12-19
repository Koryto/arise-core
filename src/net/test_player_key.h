#pragma once

#include <string>

namespace aoc::net {

/// The bot's connection key: "bot:<name>", never an ip:port, so it can never
/// collide with a real connection's key. Its own header so a TU that only
/// needs the key does not pull in the character headers of test_player.h.
inline std::string test_player_key(const std::string& name) { return "bot:" + name; }

} // namespace aoc::net
