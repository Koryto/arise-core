/// ============================================================================
/// tether_server — standalone UDP ARQ tether entry point
/// ============================================================================
///
/// Reads config/server.json and config/paths.json relative to exe directory,
/// then runs the UDP ARQ tether server on the configured port.
///
/// Usage:  tether_server.exe [port] [--session-stdin]
///   port             overrides the value in server.json (default 19021 if absent).
///   --session-stdin  the launcher owns the identity: stdin carries JSON lines
///                    {"game_token":"...","username":"..."}, open_session answers with the
///                    latest one (result=error before the first), and the tether exits when
///                    stdin reaches EOF, so a launcher that dies takes its tether with it.
/// ============================================================================

#include "platform/win_sock_compat.h"
#ifdef _WIN32
#  include <windows.h>   // GetModuleFileNameA, SetConsoleTitleA
#else
#  include <climits>     // PATH_MAX
#endif

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <nlohmann/json.hpp>

#include "services/tether/tether_service.h"
#include "util/host_port.h"  // aoc::util::parse_port, port_number

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

namespace fs = std::filesystem;

// ─── Signal handling ─────────────────────────────────────────────────────────
// A handler runs on whichever thread the signal lands on, the service's own included, so it may only store
// into a lock-free atomic: logging (spdlog's mutex) or TetherServiceImpl::stop() (a send, a join of the
// service thread, a close) from it can deadlock or join the thread it runs on. main's wait loop does both.

static std::atomic<bool> g_stop_requested{false};
static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler may only touch a lock-free atomic");

static void signal_handler(int) {
    g_stop_requested.store(true);
}

// ─── Config helpers ──────────────────────────────────────────────────────────

static std::string exe_dir() {
#ifdef _WIN32
    char buf[MAX_PATH]{};
    ::GetModuleFileNameA(nullptr, buf, MAX_PATH);
#else
    char buf[PATH_MAX]{};
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) buf[n] = '\0';
#endif
    std::string d(buf);
    const auto slash = d.find_last_of("\\/");
    return (slash != std::string::npos) ? d.substr(0, slash + 1) : "";
}

static nlohmann::json load_json(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) return {};
    try {
        nlohmann::json j;
        f >> j;
        return j;
    } catch (...) { return {}; }
}

// ─── Main ────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    // ── Logging ──────────────────────────────────────────────────────────────
    auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    fs::create_directories("logs");
    auto now_t  = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now_t);
#else
    localtime_r(&now_t, &tm);
#endif
    char ts[32]; std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", &tm);
    auto file_sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
        std::string("logs/tether-") + ts + ".log", true);
    auto logger = std::make_shared<spdlog::logger>("tether",
        spdlog::sinks_init_list{console, file_sink});
    spdlog::set_default_logger(logger);
    spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] %v");
    spdlog::flush_on(spdlog::level::info);

#ifdef _WIN32
    ::SetConsoleTitleA("Tether Server  -  AshesOfCreation Emulator");
#endif

    // ── Config ───────────────────────────────────────────────────────────────
    const std::string dir      = exe_dir();
    // Forward slashes: Windows accepts them too, whereas "config\\server.json"
    // is a single filename containing a backslash on POSIX, so the config was
    // silently never found and the ICS endpoint stayed at its default.
    auto server_cfg  = load_json(dir + "config/server.json");
    auto paths_cfg   = load_json(dir + "config/paths.json");

    uint16_t    tether_port = 19021;
    std::string ics_host    = "127.0.0.1";
    uint16_t    ics_port    = 443;
    bool        ics_tls     = true;

    // A port from config/server.json is a whole number from 1 to 65535; anything else keeps the default, and says so.
    const auto config_port = [&server_cfg](const char* key, uint16_t& port) {
        if (!server_cfg.contains(key)) return;
        const auto& value = server_cfg[key];
        std::optional<uint16_t> checked;
        if (value.is_number_integer()) checked = aoc::util::port_number(value.get<long long>());
        if (checked) {
            port = *checked;
        } else {
            spdlog::warn("config/server.json: {} is {}, not a port from 1 to 65535; keeping {}", key, value.dump(), port);
        }
    };

    if (!server_cfg.is_null()) {
        config_port("tether_port", tether_port);
        if (server_cfg.contains("ics_host") && server_cfg["ics_host"].is_string())
            ics_host = server_cfg["ics_host"].get<std::string>();
        config_port("ics_port", ics_port);
        if (server_cfg.contains("ics_tls") && server_cfg["ics_tls"].is_boolean())
            ics_tls = server_cfg["ics_tls"].get<bool>();
        spdlog::info("Loaded config/server.json");
    } else {
        spdlog::warn("config/server.json not found — using defaults");
    }

    // CLI: [port] [--session-stdin], in any order
    bool session_stdin = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--session-stdin") == 0) {
            session_stdin = true;
        } else if (const auto p = aoc::util::parse_port(argv[i])) {
            tether_port = *p;
        } else {
            spdlog::error("Invalid argument '{}', ignoring", argv[i]);
        }
    }

    // ── Banner ───────────────────────────────────────────────────────────────
    spdlog::info("================================================================");
    spdlog::info("  Tether Server  -  AshesOfCreation Emulator");
    spdlog::info("================================================================");
    spdlog::info("  UDP port  : {}", tether_port);
    spdlog::info("  ICS target: {}://{}:{}", ics_tls ? "https" : "http", ics_host, ics_port);
    spdlog::info("================================================================");

    // ── Start ────────────────────────────────────────────────────────────────
    TetherServiceImpl tether;
    tether.set_ics_endpoint(ics_host, ics_port, ics_tls);
    if (session_stdin) tether.require_launcher_session();

    if (!tether.start(tether_port)) {
        spdlog::error("Failed to start tether server on UDP:{}", tether_port);
        return 1;
    }

    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);

    // --session-stdin: one reader thread, blocking on stdin. A valid line replaces the session; EOF asks
    // main to stop. Detached: a blocking read cannot be interrupted portably, and the process ends right after.
    // The tokens are never logged, only the username.
    if (session_stdin) {
        std::thread([&tether] {
            std::string line;
            for (;;) {
                const auto status = tether::read_bounded_line(std::cin, line);
                if (status == tether::LineStatus::eof) break;
                if (status == tether::LineStatus::too_long) {
                    spdlog::warn("[Tether] session line longer than {} bytes ignored", tether::MAX_SESSION_LINE);
                } else if (auto session = tether::parse_session_line(line)) {
                    spdlog::info("[Tether] session from the launcher for '{}'", session->username);
                    tether.set_game_session(std::move(*session));
                } else {
                    spdlog::warn("[Tether] session line is not a JSON object with game_token and username; ignored");
                }
            }
            spdlog::info("[Tether] stdin closed: the launcher is gone, stopping");
            g_stop_requested.store(true);
        }).detach();
    }

    spdlog::info("Press Ctrl+C to stop.");

    // Block the main thread until a signal asks it to stop, or the service stops by itself
    while (tether.is_running() && !g_stop_requested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (g_stop_requested.load()) {
        spdlog::info("[Tether] Shutting down...");
        tether.stop();
    }

    spdlog::info("Tether server stopped.");
    return 0;
}
