// The text format of the game server's /metrics endpoint (features/metrics/data/metrics_text.h), the /proc parser, the
// log-counting sink, and the source pins that keep the counters wired to the places that own them.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#include <spdlog/logger.h>

#include "features/anticheat/data/suspect.h"
#include "features/metrics/data/metrics_text.h"
#include "features/metrics/data/server_metrics.h"
#include "features/metrics/net/log_count_sink.h"

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

namespace {

using aoc::metrics::ProcessStats;
using aoc::metrics::ServerMetrics;

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_server_metrics: FAILED: " << what << "\n";
    std::exit(1);
}

constexpr auto kRelaxed = std::memory_order_relaxed;

void test_render() {
    ServerMetrics m;
    const auto t0 = std::chrono::steady_clock::now();
    m.started = t0;
    m.players_online.store(3, kRelaxed);
    m.connections.store(4, kRelaxed);
    m.lobby_streams.store(2, kRelaxed);
    m.accounts_bound_total.store(7, kRelaxed);
    m.udp_in_packets.store(10, kRelaxed);
    m.udp_in_bytes.store(1000, kRelaxed);
    m.udp_out_packets.store(20, kRelaxed);
    m.udp_out_bytes.store(2000, kRelaxed);
    m.rpc_handler_failures.store(6, kRelaxed);
    m.npc_actors.store(5, kRelaxed);
    m.tick_ns_sum.store(1500000000, kRelaxed);
    m.tick_count.store(100, kRelaxed);
    m.tick_part_ns[static_cast<size_t>(aoc::metrics::TickPart::Lock)].store(250000000, kRelaxed);
    m.tick_slow_part_ns[static_cast<size_t>(aoc::metrics::TickPart::Players)].store(40000000, kRelaxed);
    m.tick_stage_failures[static_cast<size_t>(aoc::metrics::TickPart::Population)].store(3, kRelaxed);
    m.log_warnings.store(2, kRelaxed);
    m.log_errors.store(1, kRelaxed);

    const std::string common = R"(# HELP arise_uptime_seconds Seconds since the game server started.
# TYPE arise_uptime_seconds gauge
arise_uptime_seconds 90.000
# HELP arise_players_online Characters in the world, bots excluded.
# TYPE arise_players_online gauge
arise_players_online 3
# HELP arise_connections UDP client sessions.
# TYPE arise_connections gauge
arise_connections 4
# HELP arise_lobby_streams Bound ICS lobby streams.
# TYPE arise_lobby_streams gauge
arise_lobby_streams 2
# HELP arise_accounts_bound_total Lobby streams that bound an account since start.
# TYPE arise_accounts_bound_total counter
arise_accounts_bound_total 7
# HELP arise_udp_packets_total Game UDP datagrams received and sent.
# TYPE arise_udp_packets_total counter
arise_udp_packets_total{direction="in"} 10
arise_udp_packets_total{direction="out"} 20
# HELP arise_udp_bytes_total Game UDP bytes received and sent (wire bytes).
# TYPE arise_udp_bytes_total counter
arise_udp_bytes_total{direction="in"} 1000
arise_udp_bytes_total{direction="out"} 2000
# HELP arise_udp_in_queue_dropped_total Game UDP datagrams refused by a full inbound queue (the combat thread behind).
# TYPE arise_udp_in_queue_dropped_total counter
arise_udp_in_queue_dropped_total 0
# HELP arise_rpc_handler_failures_total Client RPC blocks whose handler threw; the rest of the packet ran.
# TYPE arise_rpc_handler_failures_total counter
arise_rpc_handler_failures_total 6
# HELP arise_npc_actors NPC actors spawned at startup (not the number alive).
# TYPE arise_npc_actors gauge
arise_npc_actors 5
# HELP arise_tick_seconds Iteration time of the combat loop (the 16 ms world tick).
# TYPE arise_tick_seconds histogram
arise_tick_seconds_bucket{le="0.002"} 0
arise_tick_seconds_bucket{le="0.004"} 0
arise_tick_seconds_bucket{le="0.006"} 0
arise_tick_seconds_bucket{le="0.008"} 0
arise_tick_seconds_bucket{le="0.010"} 0
arise_tick_seconds_bucket{le="0.012"} 0
arise_tick_seconds_bucket{le="0.016"} 0
arise_tick_seconds_bucket{le="0.020"} 0
arise_tick_seconds_bucket{le="0.033"} 0
arise_tick_seconds_bucket{le="0.050"} 0
arise_tick_seconds_bucket{le="0.100"} 0
arise_tick_seconds_bucket{le="0.250"} 0
arise_tick_seconds_bucket{le="+Inf"} 100
arise_tick_seconds_sum 1.500000000
arise_tick_seconds_count 100
# HELP arise_tick_part_seconds_total Combat loop time by part of the pass (the Lock part is the wait for the game lock).
# TYPE arise_tick_part_seconds_total counter
arise_tick_part_seconds_total{part="spawns"} 0.000000000
arise_tick_part_seconds_total{part="lock"} 0.250000000
arise_tick_part_seconds_total{part="devtools"} 0.000000000
arise_tick_part_seconds_total{part="bots"} 0.000000000
arise_tick_part_seconds_total{part="deaths"} 0.000000000
arise_tick_part_seconds_total{part="population"} 0.000000000
arise_tick_part_seconds_total{part="gathering"} 0.000000000
arise_tick_part_seconds_total{part="world"} 0.000000000
arise_tick_part_seconds_total{part="abilities"} 0.000000000
arise_tick_part_seconds_total{part="ai"} 0.000000000
arise_tick_part_seconds_total{part="movement"} 0.000000000
arise_tick_part_seconds_total{part="respawns"} 0.000000000
arise_tick_part_seconds_total{part="players"} 0.000000000
arise_tick_part_seconds_total{part="network"} 0.000000000
arise_tick_part_seconds_total{part="inbound"} 0.000000000
arise_tick_part_seconds_total{part="upkeep"} 0.000000000
# HELP arise_tick_slow_part_seconds_total The same, counting only passes longer than a 16 ms tick.
# TYPE arise_tick_slow_part_seconds_total counter
arise_tick_slow_part_seconds_total{part="spawns"} 0.000000000
arise_tick_slow_part_seconds_total{part="lock"} 0.000000000
arise_tick_slow_part_seconds_total{part="devtools"} 0.000000000
arise_tick_slow_part_seconds_total{part="bots"} 0.000000000
arise_tick_slow_part_seconds_total{part="deaths"} 0.000000000
arise_tick_slow_part_seconds_total{part="population"} 0.000000000
arise_tick_slow_part_seconds_total{part="gathering"} 0.000000000
arise_tick_slow_part_seconds_total{part="world"} 0.000000000
arise_tick_slow_part_seconds_total{part="abilities"} 0.000000000
arise_tick_slow_part_seconds_total{part="ai"} 0.000000000
arise_tick_slow_part_seconds_total{part="movement"} 0.000000000
arise_tick_slow_part_seconds_total{part="respawns"} 0.000000000
arise_tick_slow_part_seconds_total{part="players"} 0.040000000
arise_tick_slow_part_seconds_total{part="network"} 0.000000000
arise_tick_slow_part_seconds_total{part="inbound"} 0.000000000
arise_tick_slow_part_seconds_total{part="upkeep"} 0.000000000
# HELP arise_tick_stage_failures_total Combat loop parts that threw and were cut short; the rest of the pass ran.
# TYPE arise_tick_stage_failures_total counter
arise_tick_stage_failures_total{part="spawns"} 0
arise_tick_stage_failures_total{part="lock"} 0
arise_tick_stage_failures_total{part="devtools"} 0
arise_tick_stage_failures_total{part="bots"} 0
arise_tick_stage_failures_total{part="deaths"} 0
arise_tick_stage_failures_total{part="population"} 3
arise_tick_stage_failures_total{part="gathering"} 0
arise_tick_stage_failures_total{part="world"} 0
arise_tick_stage_failures_total{part="abilities"} 0
arise_tick_stage_failures_total{part="ai"} 0
arise_tick_stage_failures_total{part="movement"} 0
arise_tick_stage_failures_total{part="respawns"} 0
arise_tick_stage_failures_total{part="players"} 0
arise_tick_stage_failures_total{part="network"} 0
arise_tick_stage_failures_total{part="inbound"} 0
arise_tick_stage_failures_total{part="upkeep"} 0
# HELP arise_db_game_thread_seconds_total Time the game threads spent waiting on the database.
# TYPE arise_db_game_thread_seconds_total counter
arise_db_game_thread_seconds_total 0.000000000
# HELP arise_db_game_thread_waits_total Database round trips and pool waits on the game threads.
# TYPE arise_db_game_thread_waits_total counter
arise_db_game_thread_waits_total 0
# HELP arise_log_messages_total Log messages at warning and at error (error includes critical).
# TYPE arise_log_messages_total counter
arise_log_messages_total{level="warning"} 2
arise_log_messages_total{level="error"} 1
# HELP arise_suspect_events_total Client behaviour no honest client shows, by kind ([Suspect] log lines).
# TYPE arise_suspect_events_total counter
arise_suspect_events_total{kind="malformed"} 0
arise_suspect_events_total{kind="flood"} 0
arise_suspect_events_total{kind="reach"} 0
arise_suspect_events_total{kind="foliage_state"} 0
arise_suspect_events_total{kind="ability"} 0
arise_suspect_events_total{kind="revive"} 0
arise_suspect_events_total{kind="skill"} 0
arise_suspect_events_total{kind="movement"} 0
arise_suspect_events_total{kind="unknown_instance"} 0
arise_suspect_events_total{kind="combo"} 0
arise_suspect_events_total{kind="sale"} 0
arise_suspect_events_total{kind="player_trade"} 0
arise_suspect_events_total{kind="device"} 0
)";
    const std::string process = R"(# HELP arise_process_resident_memory_bytes Resident set size of the server process.
# TYPE arise_process_resident_memory_bytes gauge
arise_process_resident_memory_bytes 2048000
# HELP arise_process_cpu_seconds_total User plus system CPU time of the server process.
# TYPE arise_process_cpu_seconds_total counter
arise_process_cpu_seconds_total 12.500
)";
    const auto now = t0 + std::chrono::seconds(90);
    const std::string without = aoc::metrics::render(m, std::nullopt, now);
    check(without == common, "render without process stats is exactly the 16 families:\n" + without);
    check(without.find("arise_process_") == std::string::npos, "no arise_process_ line without process stats");
    const std::string with = aoc::metrics::render(m, ProcessStats{12.5, 2048000}, now);
    check(with == common + process, "render with process stats appends the two process families:\n" + with);
    ProcessStats dropping{12.5, 2048000};
    dropping.udp_receive_buffer_errors = 42;
    check(aoc::metrics::render(m, dropping, now) == common + process +
              "# HELP arise_udp_receive_buffer_drops_total UDP datagrams the kernel dropped on a full receive buffer.\n"
              "# TYPE arise_udp_receive_buffer_drops_total counter\n"
              "arise_udp_receive_buffer_drops_total 42\n",
          "the kernel's receive-buffer drops follow the process families when /proc/net/snmp was read");
    ProcessStats heap{12.5, 2048000};
    heap.heap_in_use_bytes = 300;
    heap.heap_free_bytes = 40;
    check(aoc::metrics::render(m, heap, now) == common + process +
              "# HELP arise_heap_bytes glibc heap: in use by the program, and freed but kept in the heap.\n"
              "# TYPE arise_heap_bytes gauge\n"
              "arise_heap_bytes{state=\"in_use\"} 300\n"
              "arise_heap_bytes{state=\"free\"} 40\n",
          "the heap's two numbers follow the process families when glibc gave them");

    // The suspect counters are the anticheat header's (features/anticheat/data/suspect.h), not ServerMetrics': every kind is
    // stated, and the count of one shows under its own label.
    aoc::anticheat::g_suspect_events[static_cast<size_t>(aoc::anticheat::Kind::reach)].store(7);
    const std::string counted = aoc::metrics::render(m, std::nullopt, now);
    check(counted.find("arise_suspect_events_total{kind=\"reach\"} 7\n") != std::string::npos, "a reach event is stated under kind=\"reach\"");
    check(counted.find("arise_suspect_events_total{kind=\"flood\"} 0\n") != std::string::npos, "a quiet kind reads 0, not absent");
    aoc::anticheat::g_suspect_events[static_cast<size_t>(aoc::anticheat::Kind::reach)].store(0);
}

void test_parse_proc() {
    // proc(5) stat: the comm "(a) (b)" has a space and a ')' in it; fields after the last ')' start at 3 (state), utime is 14, stime 15.
    const std::string stat = "1234 ((a) (b)) S 1 1234 1234 0 -1 4194560 100 0 0 0 250 50 0 0 20 0 1 0 100 1000000 500 18446744073709551615\n";
    const std::string statm = "250000 500 300 10 0 100 0\n";
    const auto parsed = aoc::metrics::parse_proc(stat, statm, 100, 4096);
    check(parsed.has_value(), "a whole stat line parses");
    check(parsed->cpu_seconds == 3.0, "CPU = (utime 250 + stime 50) / clk_tck 100");
    check(parsed->resident_bytes == 500u * 4096u, "RSS = resident pages x page size");

    check(!aoc::metrics::parse_proc("1234 ((a) (b)) S 1 1234 1234 0 -1 4194560 100 0 0 0 250", statm, 100, 4096), "stat cut before stime");
    check(!aoc::metrics::parse_proc("1234 comm S 1", statm, 100, 4096), "stat without a ')'");
    check(!aoc::metrics::parse_proc(stat, "250000", 100, 4096), "statm without the resident field");
    check(!aoc::metrics::parse_proc(stat, "", 100, 4096), "empty statm");
    check(!aoc::metrics::parse_proc(stat, statm, 0, 4096), "clk_tck 0");
    check(!aoc::metrics::parse_proc(stat, statm, 100, 0), "page 0");

    // proc(5) /proc/net/snmp, as Linux 6.x writes it: the Udp header line, then its values.
    const std::string snmp =
        "Icmp: InMsgs InErrors\nIcmp: 5 0\n"
        "Udp: InDatagrams NoPorts InErrors OutDatagrams RcvbufErrors SndbufErrors InCsumErrors IgnoredMulti MemErrors\n"
        "Udp: 173524386 11124 31730030 263756786 31730030 0 0 0 0\n"
        "UdpLite: InDatagrams NoPorts InErrors OutDatagrams RcvbufErrors SndbufErrors InCsumErrors IgnoredMulti MemErrors\n"
        "UdpLite: 0 0 0 0 7 0 0 0 0\n";
    check(aoc::metrics::parse_udp_rcvbuf_errors(snmp) == 31730030u, "RcvbufErrors is the Udp values line's fifth column, not UdpLite's");
    check(!aoc::metrics::parse_udp_rcvbuf_errors("Udp: InDatagrams NoPorts\nUdp: 1 2\n"), "no RcvbufErrors column");
    check(!aoc::metrics::parse_udp_rcvbuf_errors("Udp: InDatagrams RcvbufErrors\n"), "no values line");
    check(!aoc::metrics::parse_udp_rcvbuf_errors(""), "empty snmp");

#ifdef __linux__
    const auto self = aoc::metrics::read_process_stats();
    check(self && self->resident_bytes > 0, "this process has a resident set");
#ifdef __GLIBC__
    check(self->heap_in_use_bytes && *self->heap_in_use_bytes > 0, "glibc counts this process's heap");
#endif
#else
    check(!aoc::metrics::read_process_stats(), "no /proc: no stats, not zeros");
#endif
}

void test_log_sink() {
    ServerMetrics m;
    auto logger = std::make_shared<spdlog::logger>("metrics-test", std::make_shared<aoc::metrics::LogCountSink>(m));
    logger->set_level(spdlog::level::trace);
    logger->warn("w1");
    logger->warn("w2");
    logger->error("e");
    logger->critical("c");
    for (int i = 0; i < 5; ++i) logger->info("i");
    check(m.log_warnings.load() == 2, "two warnings counted");
    check(m.log_errors.load() == 2, "an error and a critical counted as errors");
}

void test_tick_buckets() {
    ServerMetrics m;
    m.record_tick(1'000'000);      // 1 ms: under 2 ms
    m.record_tick(8'000'000);      // 8 ms: on the 8 ms bound, counted under it
    m.record_tick(8'000'001);      // just over: the 10 ms bucket
    m.record_tick(400'000'000);    // a 400 ms stall: over every bound, +Inf alone
    check(m.tick_count.load() == 4 && m.tick_ns_sum.load() == 417'000'001, "record_tick adds to the sum and the count");
    const std::string text = aoc::metrics::render(m, std::nullopt, m.started);
    const auto shows = [&](const char* line) { return text.find(line) != std::string::npos; };
    check(shows("arise_tick_seconds_bucket{le=\"0.002\"} 1\n"), "a 1 ms pass is under 2 ms");
    check(shows("arise_tick_seconds_bucket{le=\"0.006\"} 1\n") && shows("arise_tick_seconds_bucket{le=\"0.008\"} 2\n"),
          "8 ms is under its own bound; the buckets add up");
    check(shows("arise_tick_seconds_bucket{le=\"0.010\"} 3\n") && shows("arise_tick_seconds_bucket{le=\"0.250\"} 3\n"),
          "8 ms and a nanosecond is in the 10 ms bucket");
    check(shows("arise_tick_seconds_bucket{le=\"+Inf\"} 4\n"), "+Inf holds the stall over every bound");
}

// ---- the call sites ----------------------------------------------------------------------------------------------------------------

std::string read_source(const char* relative) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    check(static_cast<bool>(in), std::string("source missing: ") + relative);
    std::ostringstream text;
    text << in.rdbuf();
    std::string source = text.str();
    source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());   // a checkout with CRLF line ends reads the same
    return source;
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    check(begin != std::string_view::npos, "no \"" + std::string(first) + "\" in the source");
    const auto end = source.find(last, begin);
    check(end != std::string_view::npos, "no \"" + std::string(last) + "\" after \"" + std::string(first) + "\"");
    return source.substr(begin, end - begin);
}

bool has(std::string_view text, std::string_view needle) { return text.find(needle) != std::string_view::npos; }

void test_call_sites() {
    const std::string server = read_source("src/net/game_server/game_server.cpp");

    // run_loop counts a datagram before it is classified or dropped.
    const auto received = between(server, "if (recv_len <= 0) {", "uint64_t seq = ++pkt_c2s_;");
    check(has(received, "udp_in_packets") && has(received, "udp_in_bytes"), "run_loop counts udp_in before `uint64_t seq = ++pkt_c2s_;`");
    check(!has(received, "classify_ingress("), "run_loop counts before classify_ingress");

    // The receive loop survives a packet that throws: handle_packet sits inside a try whose catch counts it as malformed.
    const auto loop = between(server, "void GameServer::run_loop()", "Client loop ended");
    const auto try_at = loop.find("try {");
    const auto call_at = loop.find("handle_packet(data, len, client_addr);");
    const auto catch_at = loop.find("catch (const std::exception&");
    check(try_at != std::string_view::npos && call_at != std::string_view::npos && try_at < call_at, "run_loop calls handle_packet inside a try");
    check(catch_at != std::string_view::npos && call_at < catch_at && has(loop.substr(catch_at), "Kind::malformed") && has(loop.substr(catch_at), "catch (...)"),
          "its catch blocks count the packet as [Suspect] malformed");
    check(loop.find("is_handshake_datagram(") < try_at && loop.find("if (tracing || proxying)") < try_at,
          "the try follows the tracing guard (test_handshake_flood pins what comes before it)");

    // combat_loop times its pass and publishes the gauges.
    const auto combat = between(server, "void GameServer::combat_loop()", "void GameServer::respawn_npc(");
    check(has(combat, "g_metrics.record_tick("), "combat_loop records the tick");
    check(has(combat, "players_online") && has(combat, "connections") && has(combat, "npc_actors"), "combat_loop stores the gauges");

    // The lobby counts a stream in where it binds and out where the stream ends.
    const std::string xclient = read_source("src/services/xclient/xclient_service.h");
    const auto bind = between(xclient, "caller.bound = true;", "caller.account_id =");
    check(has(bind, "lobby_streams.fetch_add") && has(bind, "accounts_bound_total.fetch_add"), "the lobby bind counts the stream");
    check(has(xclient, "lobby_streams.fetch_sub"), "a bound stream is counted out when it ends");

    // main.cpp: the sink is in the logger, the endpoint stops before the game does.
    const std::string main_cpp = read_source("src/main.cpp");
    const auto sink = main_cpp.find("LogCountSink");
    const auto logger = main_cpp.find("make_server_logger(\"multi\", sinks)");
    check(sink != std::string::npos && logger != std::string::npos && sink < logger, "main.cpp installs LogCountSink before the logger is built");
    const auto stop = between(main_cpp, "shutdown_watcher.join();", "game_server->stop();");
    check(has(stop, "metrics.reset();"), "main.cpp resets the endpoint between shutdown_watcher.join() and game_server->stop()");
}

}  // namespace

int main() {
    test_render();
    test_parse_proc();
    test_log_sink();
    test_tick_buckets();
    test_call_sites();
    std::cout << "test_server_metrics: ok\n";
    return 0;
}
