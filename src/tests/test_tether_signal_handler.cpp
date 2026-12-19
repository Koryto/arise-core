// tether_server (src/tether_server_main.cpp) stops on SIGINT and SIGTERM. A signal handler may do no more than store into a lock-free atomic: it runs on
// whichever thread the signal lands on, and on Linux that can be the service's own thread. The handler logged through spdlog and called
// TetherServiceImpl::stop() (a datagram send, a join of the service thread, a socket close): inside spdlog's mutex its own log line deadlocks, and from the
// service thread stop() joins the thread it runs on, which throws and ends the process (Hermes' audit, tether_server_main.cpp:41 and :43, twenty rounds;
// docs/audit-findings-2026-09.md). The handler only sets a flag, and main's wait loop logs and stops the service. tether_server is an executable, so this
// reads its source, as test_class_pass_pins.cpp does for GameServer.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const std::string source = read_source(root / "src/tether_server_main.cpp");

    // The handler's body: one statement, a store into the stop flag; no logging, no call into the service.
    const size_t start = source.find("void signal_handler(int");
    assert(start != std::string::npos);
    const size_t open = source.find('{', start);
    const size_t close = source.find('}', open);
    const std::string body = source.substr(open + 1, close - open - 1);
    assert(std::count(body.begin(), body.end(), ';') == 1);
    assert(body.find("g_stop_requested.store(true") != std::string::npos);
    assert(body.find("spdlog") == std::string::npos);
    assert(body.find("stop()") == std::string::npos);

    // The flag is an atomic the compiler proves lock-free, the only kind a handler may touch.
    assert(source.find("static std::atomic<bool> g_stop_requested") != std::string::npos);
    assert(source.find("std::atomic<bool>::is_always_lock_free") != std::string::npos);

    // main's wait loop, after the handlers are installed, reads the flag; the service is stopped from main.
    const size_t installed = source.find("std::signal(SIGTERM");
    assert(installed != std::string::npos);
    const size_t loop = source.find("while (", installed);
    assert(loop != std::string::npos);
    const std::string after = source.substr(loop);
    assert(after.substr(0, after.find('{')).find("g_stop_requested") != std::string::npos);
    assert(after.find("tether.stop()") != std::string::npos);

    std::cout << "tether signal handler checks passed\n";
}
