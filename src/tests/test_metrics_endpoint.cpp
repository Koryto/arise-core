// GET /metrics on 127.0.0.1 over a real socket (features/metrics/net/metrics_endpoint.h): the status, the content type,
// the body, the refusal of any other method or path, and a destructor that does not hang.
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>

#include <httplib.h>

#include "features/metrics/net/metrics_endpoint.h"

namespace {

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_metrics_endpoint: FAILED: " << what << "\n";
    std::exit(1);
}

}  // namespace

int main() {
    // No WSAStartup here: httplib starts Winsock itself (its static WSInit), as test_auth_api relies on.
    const auto started = std::chrono::steady_clock::now();
    {
        aoc::metrics::MetricsEndpoint endpoint;
        const int port = endpoint.start("127.0.0.1", 0);
        check(port > 0, "the endpoint binds a free port");

        httplib::Client client("127.0.0.1", port);
        client.set_keep_alive(false);
        client.set_connection_timeout(5);
        client.set_read_timeout(5);

        const auto metrics = client.Get("/metrics");
        check(static_cast<bool>(metrics), "GET /metrics gets an answer");
        check(metrics->status == 200, "GET /metrics is 200");
        check(metrics->get_header_value("Content-Type") == "text/plain; version=0.0.4; charset=utf-8",
              "the content type is the Prometheus text one: " + metrics->get_header_value("Content-Type"));
        check(metrics->body.find("arise_uptime_seconds") != std::string::npos, "the body has arise_uptime_seconds");
        check(metrics->body.find("# TYPE arise_tick_seconds histogram") != std::string::npos, "the body declares the tick histogram");

        const auto other = client.Get("/x");
        check(other && other->status == 404, "GET /x is 404");

        const auto post = client.Post("/metrics", "", "text/plain");
        check(post && post->status == 405, "POST /metrics is 405");
        check(post && post->get_header_value("Allow") == "GET", "the 405 says Allow: GET");

        const auto head = client.Head("/metrics");
        check(head && head->status == 405, "HEAD /metrics is 405");
    }   // the destructor stops the listener and joins its thread
    check(std::chrono::steady_clock::now() - started < std::chrono::seconds(10), "the whole test ran without a hang");

    // Destruction on its own is quick: nothing is waiting on a client.
    const auto before = std::chrono::steady_clock::now();
    { aoc::metrics::MetricsEndpoint idle; check(idle.start("127.0.0.1", 0) > 0, "a second endpoint binds"); }
    check(std::chrono::steady_clock::now() - before < std::chrono::seconds(1), "the destructor returns within 1 s");

#ifndef _WIN32   // the Windows side (SO_EXCLUSIVEADDRUSE) has not been run
    // A port that is taken is -1, not an exception.
    aoc::metrics::MetricsEndpoint first;
    const int taken = first.start("127.0.0.1", 0);
    aoc::metrics::MetricsEndpoint second;
    check(second.start("127.0.0.1", static_cast<uint32_t>(taken)) == -1, "a taken port is -1");
#endif

    std::cout << "test_metrics_endpoint: ok\n";
    return 0;
}
