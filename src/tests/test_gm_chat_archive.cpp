// Archive rotation, queue bounds and seven-day cleanup stay separate from the permission-filtered live feed.
#undef NDEBUG
#include "features/gm_tools/storage/chat_archive.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace aoc::gm_tools;
struct Temporary {
    fs::path path = fs::temp_directory_path() / ("arise-chat-history-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { fs::create_directories(path); }
    ~Temporary() { std::error_code error; fs::remove_all(path, error); }
};
ChatMessage message(uint64_t id, size_t length = 40) {
    return {id, "2026-10-25T12:00:00.000Z", "tell", "Alice", std::string(32, 'a'), std::string(length, 'x'), "Bob", std::string(32, 'b'), true};
}
std::vector<fs::path> files(const fs::path& root) {
    std::vector<fs::path> out;
    for (const auto& file : fs::directory_iterator(root)) if (file.path().extension() == ".jsonl") out.push_back(file.path());
    return out;
}
void rotation_and_restart() {
    Temporary root;
    ChatArchiveOptions options{root.path};
    options.segment_bytes = 1024;
    options.total_bytes = 2048;
    options.max_files = 2;
    options.feed_id = "test-live-session";
    {
        ChatArchive archive(options);
        for (uint64_t id = 1; id <= 20; ++id) assert(archive.enqueue(message(id, 350), {std::string(32, 'a'), std::string(32, 'b')}, true, {}));
        archive.flush();
        const auto status = archive.status();
        assert(status.enabled && status.healthy && status.written == 20 && status.dropped == 0 && status.queued == 0 && status.max_bytes == 2048);
    }
    uint64_t bytes = 0;
    auto saved = files(root.path);
    assert(saved.size() <= 2 && !saved.empty());
    bool last_found = false;
    for (const auto& path : saved) {
        assert(fs::file_size(path) <= 1024);
        bytes += fs::file_size(path);
#ifndef _WIN32
        assert((fs::status(path).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
        std::ifstream file(path);
        for (std::string line; std::getline(file, line);) {
            const auto row = nlohmann::json::parse(line);
            assert(row["feed_id"] == "test-live-session");
            assert(row["private"] == true && row["gm"] == true && row["audience_accounts"].size() == 2 && row["target"] == "Bob");
            last_found = last_found || row["id"] == 20;
        }
    }
    assert(bytes <= 2048 && last_found);
    {
        ChatArchive restarted(options);
        assert(restarted.enqueue(message(21, 350), {}, false, {}));
        restarted.flush();
        assert(restarted.status().healthy && restarted.status().written == 1);
    }
    bytes = 0;
    for (const auto& path : files(root.path)) bytes += fs::file_size(path);
    assert(bytes <= 2048);
}
void expiry_when_idle_and_queue_bounds() {
    Temporary root;
    std::atomic<int64_t> seconds{1'800'000'000};
    ChatArchiveOptions options{root.path};
    options.clock = [&] { return std::chrono::system_clock::time_point(std::chrono::seconds(seconds.load())); };
    ChatArchive archive(options);
    assert(archive.enqueue(message(1), {}, false, {}));
    archive.flush();
    assert(files(root.path).size() == 1);
    seconds += 6 * 24 * 3600;
    archive.flush();
    assert(files(root.path).size() == 1);
    seconds += 2 * 24 * 3600;
    archive.flush(); // Requests the same idle sweep the worker runs every minute.
    assert(files(root.path).empty());
    ChatArchiveOptions tiny{root.path / "tiny"};
    tiny.queue_bytes = 1;
    ChatArchive bounded(tiny);
    assert(!bounded.enqueue(message(2), {}, false, {}));
    bounded.flush();
    assert(bounded.status().dropped == 1 && bounded.status().written == 0);
}
void failure_does_not_break_live_chat() {
    Temporary root;
    const auto blocker = root.path / "not-a-directory";
    std::ofstream(blocker) << "file";
    ChatArchive archive(ChatArchiveOptions{blocker / "chat"});
    assert(archive.enqueue(message(1), {}, false, {}));
    archive.flush();
    assert(!archive.status().healthy && archive.status().dropped == 1);
    ChatFeed feed;
    feed.enable_archive(blocker / "chat");
    feed.append("global", std::string(32, 'a'), "Alice", "Live chat still works");
    assert(feed.read({}).messages.size() == 1);
}
}
int main() {
    rotation_and_restart();
    expiry_when_idle_and_queue_bounds();
    failure_does_not_break_live_chat();
    std::cout << "GM chat archive: rotation, retention, queue bounds, privacy and write failure pass\n";
}
