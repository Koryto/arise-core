// ProxyLogger (util/proxy_logger.h), issue #31: the protocol observations is opt-in
// and no longer flushes per packet. Proves (a) nothing is written or opened
// while it is disabled, (b) one JSONL line per log_udp call while enabled,
// with the keys src/protocol/tools read, (c) the file is complete after
// close(), and that close() turns later calls back into no-ops.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/proxy_logger.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<std::string> read_lines(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::vector<std::string> out;
    std::string line;
    while (std::getline(in, line)) out.push_back(line);
    return out;
}

}  // namespace

int main() {
    const fs::path path = fs::temp_directory_path() / "aoc_test_proxy_logger.jsonl";
    fs::remove(path);

    auto& log = ProxyLogger::instance();
    const uint8_t pkt[] = {0x01, 0x02, 0x03, 0x04, 0xab};

    // (a) Disabled: enabled() is false, log_udp writes nothing, no file exists.
    assert(!log.enabled());
    log.log_udp("C>S", "127.0.0.1:7777", pkt, sizeof(pkt), "ignored");
    log.log_event("x", "ignored");
    assert(!fs::exists(path));

    // (b) Enabled: the session_start header, then one line per call.
    log.open(path.string());
    assert(log.enabled());
    log.log_udp("C>S", "127.0.0.1:7777", pkt, sizeof(pkt), "first");
    log.log_udp("S>C", "127.0.0.1:7777", pkt, sizeof(pkt), "second");
    log.log_udp("S>C", "127.0.0.1:7777", pkt, 3, "");  // under 4 bytes: no hdr

    // (c) After close() the file holds every line, whole and parseable.
    log.close();
    assert(!log.enabled());
    log.log_udp("C>S", "127.0.0.1:7777", pkt, sizeof(pkt), "after close");

    const auto lines = read_lines(path);
    assert(lines.size() == 4);  // session_start + 3 packets, nothing after close

    const auto hdr = nlohmann::json::parse(lines[0]);
    assert(hdr["event"] == "session_start");

    const auto a = nlohmann::json::parse(lines[1]);
    assert(a["service"] == "game_udp");
    assert(a["dir"] == "C>S");
    assert(a["remote"] == "127.0.0.1:7777");
    assert(a["size"] == 5);
    assert(a["desc"] == "first");
    assert(a["hex"] == "01020304ab");
    assert(a["hdr"]["b0"] == 1 && a["hdr"]["b3"] == 4 && a["hdr"]["last"] == 0xab);
    assert(a.contains("ts"));

    const auto b = nlohmann::json::parse(lines[2]);
    assert(b["dir"] == "S>C" && b["desc"] == "second");

    const auto c = nlohmann::json::parse(lines[3]);
    assert(c["size"] == 3 && c["hex"] == "010203" && !c.contains("hdr"));

    // Reopening after close appends and re-enables.
    log.open(path.string());
    assert(log.enabled());
    log.log_udp("C>S", "r", pkt, sizeof(pkt), "again");
    log.close();
    assert(read_lines(path).size() == 4 + 1 + 1);

    fs::remove(path);
    std::cout << "test_proxy_logger: OK\n";
    return 0;
}
