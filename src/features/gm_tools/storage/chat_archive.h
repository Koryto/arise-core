#pragma once
// Operator-owned chat history. Only the bounded live feed is exposed through chat.list.
#include "features/gm_tools/data/chat_feed.h"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

namespace aoc::gm_tools {

// Disk and queue budgets are operator storage limits, independent of game protocol values.
struct ChatArchiveOptions {
    std::filesystem::path directory;
    uint64_t segment_bytes = 8 * 1024 * 1024;
    uint64_t total_bytes = 512 * 1024 * 1024;
    size_t queue_bytes = 8 * 1024 * 1024;
    size_t max_files = 1024; // enough 8 MiB segments for the registry's largest 8 GiB disk budget
    std::chrono::hours retention = std::chrono::hours(24 * 7);
    std::function<std::chrono::system_clock::time_point()> clock = std::chrono::system_clock::now;
    std::string feed_id;
};
class ChatArchive {
public:
    explicit ChatArchive(ChatArchiveOptions options);
    ~ChatArchive();
    ChatArchive(const ChatArchive&) = delete;
    ChatArchive& operator=(const ChatArchive&) = delete;
    // Copies into a bounded queue; no filesystem work or JSON encoding occurs on the caller's thread.
    bool enqueue(const ChatMessage& message, const std::vector<std::string>& audience, bool private_channel,
                 std::chrono::system_clock::time_point when);
    ChatArchiveStatus status() const;
    void flush(); // waits for the worker; used only by tests/shutdown, never the game thread
private:
    struct Entry { ChatMessage message; std::vector<std::string> audience; bool private_channel; size_t bytes; };
    ChatArchiveOptions options_;
    mutable std::mutex mutex_;
    std::condition_variable ready_, drained_;
    std::deque<Entry> queue_;
    size_t queue_bytes_ = 0;
    ChatArchiveStatus status_;
    bool stopping_ = false, busy_ = false, sweep_requested_ = true;
    std::thread thread_;
    std::filesystem::path current_;
    std::ofstream output_;
    uint64_t current_bytes_ = 0, file_sequence_ = 0;
    int64_t current_day_ = -1;

    void run();
    void write(const Entry& entry);
    void prune(uint64_t incoming = 0);
    void open_segment();
};

} // namespace aoc::gm_tools
