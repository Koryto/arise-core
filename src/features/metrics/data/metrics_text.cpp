#include "features/metrics/data/metrics_text.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#ifdef __linux__
#include <unistd.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "features/anticheat/data/suspect.h"

namespace aoc::metrics {

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;

void family(std::string& out, const char* name, const char* type, const char* help) {
    out += "# HELP ";
    out += name;
    out += ' ';
    out += help;
    out += "\n# TYPE ";
    out += name;
    out += ' ';
    out += type;
    out += '\n';
}

void line(std::string& out, const char* series, const std::string& value) {
    out += series;
    out += ' ';
    out += value;
    out += '\n';
}

std::string num(uint64_t value) { return std::to_string(value); }

std::string fixed(double value, int digits) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.*f", digits, value);
    return buf;
}

// The next whitespace-separated token of `text` from `pos`, advancing `pos`.
std::string_view next_token(std::string_view text, size_t& pos) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\n' || text[pos] == '\t')) ++pos;
    const size_t begin = pos;
    while (pos < text.size() && text[pos] != ' ' && text[pos] != '\n' && text[pos] != '\t') ++pos;
    return text.substr(begin, pos - begin);
}

bool to_u64(std::string_view token, uint64_t& value) {
    if (token.empty()) return false;
    const std::string copy(token);
    char* end = nullptr;
    value = std::strtoull(copy.c_str(), &end, 10);
    return *end == '\0';
}

}  // namespace

std::string render(const ServerMetrics& m, std::optional<ProcessStats> process, std::chrono::steady_clock::time_point now) {
    std::string out;
    family(out, "arise_uptime_seconds", "gauge", "Seconds since the game server started.");
    line(out, "arise_uptime_seconds", fixed(std::chrono::duration<double>(now - m.started).count(), 3));
    family(out, "arise_players_online", "gauge", "Characters in the world, bots excluded.");
    line(out, "arise_players_online", num(m.players_online.load(kRelaxed)));
    family(out, "arise_connections", "gauge", "UDP client sessions.");
    line(out, "arise_connections", num(m.connections.load(kRelaxed)));
    family(out, "arise_lobby_streams", "gauge", "Bound ICS lobby streams.");
    line(out, "arise_lobby_streams", num(m.lobby_streams.load(kRelaxed)));
    family(out, "arise_accounts_bound_total", "counter", "Lobby streams that bound an account since start.");
    line(out, "arise_accounts_bound_total", num(m.accounts_bound_total.load(kRelaxed)));
    family(out, "arise_udp_packets_total", "counter", "Game UDP datagrams received and sent.");
    line(out, "arise_udp_packets_total{direction=\"in\"}", num(m.udp_in_packets.load(kRelaxed)));
    line(out, "arise_udp_packets_total{direction=\"out\"}", num(m.udp_out_packets.load(kRelaxed)));
    family(out, "arise_udp_bytes_total", "counter", "Game UDP bytes received and sent (wire bytes).");
    line(out, "arise_udp_bytes_total{direction=\"in\"}", num(m.udp_in_bytes.load(kRelaxed)));
    line(out, "arise_udp_bytes_total{direction=\"out\"}", num(m.udp_out_bytes.load(kRelaxed)));
    family(out, "arise_udp_in_queue_dropped_total", "counter", "Game UDP datagrams refused by a full inbound queue (the combat thread behind).");
    line(out, "arise_udp_in_queue_dropped_total", num(m.udp_in_queue_dropped.load(kRelaxed)));
    // net/rpc/rpc_handler_failure.h: a handler's own failure, not the client's, so not among arise_suspect_events_total.
    family(out, "arise_rpc_handler_failures_total", "counter", "Client RPC blocks whose handler threw; the rest of the packet ran.");
    line(out, "arise_rpc_handler_failures_total", num(m.rpc_handler_failures.load(kRelaxed)));
    family(out, "arise_npc_actors", "gauge", "NPC actors spawned at startup (not the number alive).");
    line(out, "arise_npc_actors", num(m.npc_actors.load(kRelaxed)));
    family(out, "arise_tick_seconds", "histogram", "Iteration time of the combat loop (the 16 ms world tick).");
    const uint64_t ticks = m.tick_count.load(kRelaxed);
    uint64_t at_or_under = 0;
    for (size_t i = 0; i < kTickBucketsS.size(); ++i) {
        at_or_under += m.tick_bucket[i].load(kRelaxed);
        line(out, ("arise_tick_seconds_bucket{le=\"" + fixed(kTickBucketsS[i], 3) + "\"}").c_str(), num(at_or_under));
    }
    // +Inf is the count, read once: a pass recorded between the loads above and here lands in both, never in neither.
    line(out, "arise_tick_seconds_bucket{le=\"+Inf\"}", num(ticks));
    line(out, "arise_tick_seconds_sum", fixed(static_cast<double>(m.tick_ns_sum.load(kRelaxed)) / 1e9, 9));
    line(out, "arise_tick_seconds_count", num(ticks));
    // features/metrics/data/tick_profile.h: one series per part, all of them, as arise_suspect_events_total below.
    family(out, "arise_tick_part_seconds_total", "counter", "Combat loop time by part of the pass (the Lock part is the wait for the game lock).");
    for (size_t part = 0; part < kTickParts; ++part)
        line(out, (std::string("arise_tick_part_seconds_total{part=\"") + tick_part_name(static_cast<TickPart>(part)) + "\"}").c_str(),
             fixed(static_cast<double>(m.tick_part_ns[part].load(kRelaxed)) / 1e9, 9));
    family(out, "arise_tick_slow_part_seconds_total", "counter", "The same, counting only passes longer than a 16 ms tick.");
    for (size_t part = 0; part < kTickParts; ++part)
        line(out, (std::string("arise_tick_slow_part_seconds_total{part=\"") + tick_part_name(static_cast<TickPart>(part)) + "\"}").c_str(),
             fixed(static_cast<double>(m.tick_slow_part_ns[part].load(kRelaxed)) / 1e9, 9));
    // features/metrics/net/tick_stage_guard.h: the same parts, each pass one of them threw in.
    family(out, "arise_tick_stage_failures_total", "counter", "Combat loop parts that threw and were cut short; the rest of the pass ran.");
    for (size_t part = 0; part < kTickParts; ++part)
        line(out, (std::string("arise_tick_stage_failures_total{part=\"") + tick_part_name(static_cast<TickPart>(part)) + "\"}").c_str(),
             num(m.tick_stage_failures[part].load(kRelaxed)));
    // storage/postgres/wait_ledger.h: the combat and receive threads' round trips to Postgres, and their waits for a pool connection.
    family(out, "arise_db_game_thread_seconds_total", "counter", "Time the game threads spent waiting on the database.");
    line(out, "arise_db_game_thread_seconds_total", fixed(static_cast<double>(m.game_thread_db.ns.load(kRelaxed)) / 1e9, 9));
    family(out, "arise_db_game_thread_waits_total", "counter", "Database round trips and pool waits on the game threads.");
    line(out, "arise_db_game_thread_waits_total", num(m.game_thread_db.statements.load(kRelaxed)));
    family(out, "arise_log_messages_total", "counter", "Log messages at warning and at error (error includes critical).");
    line(out, "arise_log_messages_total{level=\"warning\"}", num(m.log_warnings.load(kRelaxed)));
    line(out, "arise_log_messages_total{level=\"error\"}", num(m.log_errors.load(kRelaxed)));
    // features/anticheat/data/suspect.h: one series per Kind, all of them, so a quiet kind reads 0 and not "no data".
    family(out, "arise_suspect_events_total", "counter", "Client behaviour no honest client shows, by kind ([Suspect] log lines).");
    for (size_t kind = 0; kind < aoc::anticheat::kKindCount; ++kind)
        line(out, (std::string("arise_suspect_events_total{kind=\"") + aoc::anticheat::kind_name(static_cast<aoc::anticheat::Kind>(kind)) + "\"}").c_str(),
             num(aoc::anticheat::g_suspect_events[kind].load(kRelaxed)));
    if (process) {
        family(out, "arise_process_resident_memory_bytes", "gauge", "Resident set size of the server process.");
        line(out, "arise_process_resident_memory_bytes", num(process->resident_bytes));
        family(out, "arise_process_cpu_seconds_total", "counter", "User plus system CPU time of the server process.");
        line(out, "arise_process_cpu_seconds_total", fixed(process->cpu_seconds, 3));
        if (process->heap_in_use_bytes && process->heap_free_bytes) {
            family(out, "arise_heap_bytes", "gauge", "glibc heap: in use by the program, and freed but kept in the heap.");
            line(out, "arise_heap_bytes{state=\"in_use\"}", num(*process->heap_in_use_bytes));
            line(out, "arise_heap_bytes{state=\"free\"}", num(*process->heap_free_bytes));
        }
        if (process->udp_receive_buffer_errors) {
            family(out, "arise_udp_receive_buffer_drops_total", "counter", "UDP datagrams the kernel dropped on a full receive buffer.");
            line(out, "arise_udp_receive_buffer_drops_total", num(*process->udp_receive_buffer_errors));
        }
    }
    return out;
}

std::optional<ProcessStats> parse_proc(std::string_view stat, std::string_view statm, long clk_tck, long page) {
    if (clk_tck <= 0 || page <= 0) return std::nullopt;
    // proc(5): "pid (comm) state ppid ..." -- comm is free text, so count from the last ')'. After it, field 3 (state)
    // is token 0, hence utime (field 14) is token 11 and stime (field 15) is token 12.
    const size_t close = stat.rfind(')');
    if (close == std::string_view::npos) return std::nullopt;
    size_t pos = close + 1;
    uint64_t utime = 0, stime = 0;
    for (int token = 0; token <= 12; ++token) {
        const std::string_view field = next_token(stat, pos);
        if (field.empty()) return std::nullopt;
        if (token == 11 && !to_u64(field, utime)) return std::nullopt;
        if (token == 12 && !to_u64(field, stime)) return std::nullopt;
    }
    // proc(5) statm: "size resident shared ..." in pages.
    size_t at = 0;
    next_token(statm, at);
    uint64_t resident = 0;
    if (!to_u64(next_token(statm, at), resident)) return std::nullopt;
    return ProcessStats{static_cast<double>(utime + stime) / static_cast<double>(clk_tck),
                        resident * static_cast<uint64_t>(page)};
}

std::optional<uint64_t> parse_udp_rcvbuf_errors(std::string_view snmp) {
    // proc(5) /proc/net/snmp: per protocol a header line of column names, then a line of values, both "Udp: ...".
    const size_t names = snmp.find("Udp: ");
    if (names == std::string_view::npos) return std::nullopt;
    const size_t values = snmp.find("Udp: ", names + 1);
    if (values == std::string_view::npos) return std::nullopt;
    const size_t names_end = snmp.find('\n', names);
    if (names_end == std::string_view::npos || names_end > values) return std::nullopt;
    const std::string_view header = snmp.substr(names, names_end - names);
    size_t at = 0, column = 0;
    std::string_view name = next_token(header, at);
    for (; !name.empty() && name != "RcvbufErrors"; name = next_token(header, at)) ++column;
    if (name.empty()) return std::nullopt;
    size_t pos = values;
    std::string_view field;
    for (size_t i = 0; i <= column; ++i) field = next_token(snmp, pos);
    uint64_t errors = 0;
    if (!to_u64(field, errors)) return std::nullopt;
    return errors;
}

std::optional<ProcessStats> read_process_stats() {
#ifdef __linux__
    const auto slurp = [](const char* path) {
        std::ifstream in(path);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    auto stats = parse_proc(slurp("/proc/self/stat"), slurp("/proc/self/statm"), sysconf(_SC_CLK_TCK), sysconf(_SC_PAGESIZE));
    if (stats) stats->udp_receive_buffer_errors = parse_udp_rcvbuf_errors(slurp("/proc/net/snmp"));
#ifdef __GLIBC__
    // mallinfo2(3): uordblks + hblkhd are the bytes allocated (heap and mmapped chunks), fordblks the free ones kept.
    if (stats) {
        const struct mallinfo2 info = mallinfo2();
        stats->heap_in_use_bytes = info.uordblks + info.hblkhd;
        stats->heap_free_bytes = info.fordblks;
    }
#endif
    return stats;
#else
    return std::nullopt;   // /proc is Linux's; no number is better than a 0
#endif
}

}  // namespace aoc::metrics
