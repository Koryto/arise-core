// The bodies of rpc_handler_failure.h; the header's own file comment explains the thing.
#include "net/rpc/rpc_handler_failure.h"

#include "features/metrics/data/server_metrics.h"
#include "net/connection/handshake_service.h"

#include <spdlog/spdlog.h>

namespace aoc::net::rpc {

namespace {

/// Counts the failure, and says whether this one gets a line: the process's first twenty, then every thousandth, so a
/// handler that throws on every call cannot flood the log (the line says how many there were).
bool count_failure(uint64_t& n) {
    n = aoc::metrics::g_metrics.rpc_handler_failures.fetch_add(1, std::memory_order_relaxed) + 1;
    return aoc::net::log_this_one(n);
}

}  // namespace

void actor_handler_failed(std::string_view client_key, uint32_t channel, uint32_t field, NetFunctionTable::Cache cache,
                          std::string_view what) {
    uint64_t n = 0;
    if (!count_failure(n)) return;
    spdlog::error("[RPC] ch={} field {} ({}) from {} threw: {} ({} such)", channel, field,
                  NetFunctionTable::describe(field, cache), client_key, what, n);
}

void component_handler_failed(std::string_view client_key, uint32_t channel, std::string_view what) {
    uint64_t n = 0;
    if (!count_failure(n)) return;
    spdlog::error("[RPC] ch={} component block from {} threw: {} ({} such)", channel, client_key, what, n);
}

}  // namespace aoc::net::rpc
