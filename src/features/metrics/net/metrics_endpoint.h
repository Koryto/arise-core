// The Prometheus scrape endpoint: GET /metrics on its own port, answering from g_metrics without a game lock.
// httplib.h is 800 KB; it is included by metrics_endpoint.cpp alone, so this header only names the type.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace httplib {
class Server;
}

namespace aoc::metrics {

class MetricsEndpoint {
public:
    MetricsEndpoint();
    ~MetricsEndpoint();   // stops the listener and joins its thread
    MetricsEndpoint(const MetricsEndpoint&) = delete;
    MetricsEndpoint& operator=(const MetricsEndpoint&) = delete;

    /// Binds `host:port` and serves on a thread of its own. Returns the bound port (port 0 picks any free one), or -1
    /// when the bind failed (the caller logs it and carries on without the endpoint).
    int start(const std::string& host, uint32_t port);

private:
    std::unique_ptr<httplib::Server> server_;
    std::thread thread_;
};

}  // namespace aoc::metrics
