#include "features/metrics/net/metrics_endpoint.h"

#include <httplib.h>

#include "features/metrics/data/metrics_text.h"

namespace aoc::metrics {

MetricsEndpoint::MetricsEndpoint() = default;

MetricsEndpoint::~MetricsEndpoint() {
    if (server_) server_->stop();
    if (thread_.joinable()) thread_.join();
}

int MetricsEndpoint::start(const std::string& host, uint32_t port) {
    if (server_ || port > 65535) return -1;
    auto server = std::make_unique<httplib::Server>();
    // One scrape every 15 s from one Prometheus: one worker is enough, and a stuck client holds at most 5 s of it.
    server->new_task_queue = [] { return new httplib::ThreadPool(1); };
    // httplib's default is SO_REUSEPORT, which lets a second process bind the same port without an error: a port taken by another
    // server would go unnoticed here. Plain SO_REUSEADDR (a restart rebinds past TIME_WAIT) still refuses a live listener;
    // on Windows SO_REUSEADDR would allow the hijack, so the port is taken exclusively.
    server->set_socket_options([](socket_t sock) {
#ifdef _WIN32
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    });
    server->set_read_timeout(5);
    server->set_write_timeout(5);
    // Before routing, so that HEAD (which httplib would otherwise answer from the GET handler) is refused as well.
    server->set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        if (req.method == "GET") return httplib::Server::HandlerResponse::Unhandled;
        res.status = 405;
        res.set_header("Allow", "GET");
        return httplib::Server::HandlerResponse::Handled;
    });
    server->Get("/metrics", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(render(g_metrics, read_process_stats()), "text/plain; version=0.0.4; charset=utf-8");
    });

    const int bound = port == 0 ? server->bind_to_any_port(host) : (server->bind_to_port(host, static_cast<int>(port)) ? static_cast<int>(port) : -1);
    if (bound <= 0) return -1;
    server_ = std::move(server);
    thread_ = std::thread([this] { server_->listen_after_bind(); });
    server_->wait_until_ready();
    return bound;
}

}  // namespace aoc::metrics
