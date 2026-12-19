// GameServer::stop() (net/game_server/game_server.cpp) winds down every thread that calls back into the server before the destructor tears its members
// down. The native connect sequencer runs a thread of its own that sends a keepalive through the server every 200 ms (send_keepalive_for ->
// connection_upkeep_locked, which reaches clients_, station_craft_ and processing_jobs_), and stop() never stopped it: it ran on until
// the sequencer's own destructor joined it, after the members declared below it (station_craft_, processing_jobs_ and more) were already destroyed,
// so a player connected at shutdown left that thread working on freed objects (Hermes' audit, native_connect_sequencer.cpp:57). GameServer needs a
// live database, so this reads its source, as test_class_pass_pins.cpp does: stop() stops the sequencer, after joining the receive thread that replaces it.
#ifdef NDEBUG
#undef NDEBUG
#endif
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

// The body of the first function that starts with `signature`, up to its matching closing brace.
std::string body_of(const std::string& source, const std::string& signature) {
    const size_t start = source.find(signature);
    assert(start != std::string::npos);
    size_t i = source.find('{', start);
    assert(i != std::string::npos);
    const size_t open = i;
    int depth = 0;
    for (; i < source.size(); ++i) {
        if (source[i] == '{') ++depth;
        if (source[i] == '}' && --depth == 0) break;
    }
    assert(i < source.size());
    return source.substr(open + 1, i - open - 1);
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const std::string stop = body_of(read_source(root / "src/net/game_server/game_server.cpp"), "void GameServer::stop() {");

    const size_t receive_joined = stop.find("if (thread_.joinable()) thread_.join();");
    assert(receive_joined != std::string::npos);
    const size_t sequencer_stopped = stop.find("drivers_.stop()");
    assert(sequencer_stopped != std::string::npos);
    // After the receive thread: that thread is the one that starts and retires drivers_' sequencers on a new connection.
    assert(sequencer_stopped > receive_joined);

    std::cout << "game server stop checks passed\n";
}
