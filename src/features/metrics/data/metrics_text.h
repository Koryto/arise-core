// The Prometheus text exposition format (version 0.0.4) of a ServerMetrics, and the Linux process numbers that
// are the only series not kept in it. Pure: no sockets, no clock unless asked.
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "features/metrics/data/server_metrics.h"

namespace aoc::metrics {

struct ProcessStats {
    double cpu_seconds = 0;
    uint64_t resident_bytes = 0;
    // UDP datagrams the kernel dropped because a socket's receive buffer was full (/proc/net/snmp RcvbufErrors, the
    // network namespace's, so the game container's). Absent: no arise_udp_receive_buffer_drops_total line.
    std::optional<uint64_t> udp_receive_buffer_errors;
    // glibc's own count (mallinfo2): bytes handed out and still held by the program, and bytes freed but kept in the
    // heap. A growing first is data kept (a leak or a cache that never lets go), a growing second fragmentation.
    // Absent off glibc: no arise_heap_ line.
    std::optional<uint64_t> heap_in_use_bytes, heap_free_bytes;
};

/// The fixed series, each with # HELP and # TYPE. `process` absent: no arise_process_ or arise_udp_receive_ line (not written as 0).
/// `now` is a parameter so that a test can pin the uptime.
std::string render(const ServerMetrics& metrics, std::optional<ProcessStats> process,
                   std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

/// Contents of /proc/self/stat and /proc/self/statm. CPU = (utime + stime) / clk_tck; the command name in
/// stat may hold spaces and parentheses, so the fields are counted after the LAST ')'. nullopt on truncated input.
std::optional<ProcessStats> parse_proc(std::string_view stat, std::string_view statm, long clk_tck, long page);

/// The RcvbufErrors column of the "Udp:" header and value lines of /proc/net/snmp. nullopt when either is missing.
std::optional<uint64_t> parse_udp_rcvbuf_errors(std::string_view snmp);

/// Linux: reads /proc/self and /proc/net/snmp. Elsewhere: nullopt.
std::optional<ProcessStats> read_process_stats();

}  // namespace aoc::metrics
