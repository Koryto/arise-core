#pragma once
// The server's logger never makes a game thread wait for its output. Lines go into a queue and one thread of spdlog's
// writes them; when the output stalls the queue fills and the oldest queued lines are dropped, never the caller held.
// 2026-11-29 the journal on the game host stopped taking writes (the host's dirty-page limit was full of a backup stuck
// on a dead NAS share): with a synchronous logger every thread that logged blocked on stdout, the log fell three hours
// behind and then the world stood still until every client timed out.
#include <spdlog/async.h>
#include <spdlog/async_logger.h>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace aoc::config {

/// 16 384 lines is about two minutes of a busy server (~145 lines a second) before the oldest go.
inline constexpr std::size_t kLogQueueLines = 16384;

inline std::shared_ptr<spdlog::logger> make_server_logger(std::string name, const std::vector<spdlog::sink_ptr>& sinks,
                                                          std::size_t queue_lines = kLogQueueLines) {
    spdlog::init_thread_pool(queue_lines, 1);
    return std::make_shared<spdlog::async_logger>(std::move(name), sinks.begin(), sinks.end(), spdlog::thread_pool(),
                                                  spdlog::async_overflow_policy::overrun_oldest);
}

}  // namespace aoc::config
