#include "features/gm_tools/storage/chat_archive.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <regex>
#include <stdexcept>
#include <utility>

namespace aoc::gm_tools {
namespace fs = std::filesystem;
namespace {
bool archive_name(const fs::path& path) {
    static const std::regex pattern(R"(chat-[0-9]{1,12}-[0-9]{1,10}\.jsonl)");
    return std::regex_match(path.filename().string(), pattern);
}
int64_t unix_seconds(std::chrono::system_clock::time_point when) {
    return std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count();
}
fs::file_time_type file_time(std::chrono::system_clock::time_point when) {
    // file_clock's epoch/conversion API differs across supported standard libraries.
    return fs::file_time_type::clock::now() + std::chrono::duration_cast<fs::file_time_type::duration>(when - std::chrono::system_clock::now());
}
size_t entry_bytes(const ChatMessage& message, const std::vector<std::string>& audience) {
    size_t bytes = sizeof(ChatMessage) + message.time.size() + message.channel.size() + message.sender.size() +
        message.character_id.size() + message.text.size() + message.target.size() + message.target_character_id.size();
    for (const auto& account : audience) bytes += sizeof(std::string) + account.size();
    return bytes;
}
}

ChatArchive::ChatArchive(ChatArchiveOptions options) : options_(std::move(options)) {
    if (options_.directory.empty() || !options_.segment_bytes || options_.total_bytes < options_.segment_bytes ||
        !options_.queue_bytes || !options_.max_files || options_.retention <= std::chrono::hours::zero() || !options_.clock)
        throw std::invalid_argument("Chat archive needs a directory and positive bounded storage budgets");
    status_.enabled = true;
    status_.max_bytes = options_.total_bytes;
    thread_ = std::thread([this] { run(); });
}
ChatArchive::~ChatArchive() {
    { std::lock_guard lock(mutex_); stopping_ = true; }
    ready_.notify_one();
    if (thread_.joinable()) thread_.join();
}
bool ChatArchive::enqueue(const ChatMessage& message, const std::vector<std::string>& audience, bool private_channel,
                          std::chrono::system_clock::time_point) {
    const size_t bytes = entry_bytes(message, audience);
    std::lock_guard lock(mutex_);
    if (stopping_ || bytes > options_.queue_bytes || queue_bytes_ > options_.queue_bytes - bytes || queue_.size() >= 4096) {
        ++status_.dropped;
        return false;
    }
    queue_.push_back({message, audience, private_channel, bytes});
    queue_bytes_ += bytes;
    status_.queued = queue_.size();
    ready_.notify_one();
    return true;
}
ChatArchiveStatus ChatArchive::status() const { std::lock_guard lock(mutex_); return status_; }
void ChatArchive::flush() {
    std::unique_lock lock(mutex_);
    sweep_requested_ = true;
    ready_.notify_one();
    drained_.wait(lock, [this] { return queue_.empty() && !busy_ && !sweep_requested_; });
}
void ChatArchive::open_segment() {
    if (output_.is_open()) output_.close();
    const int64_t now = unix_seconds(options_.clock());
    do { current_ = options_.directory / ("chat-" + std::to_string(now) + "-" + std::to_string(++file_sequence_) + ".jsonl"); }
    while (fs::exists(current_));
    output_.open(current_, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!output_) throw std::runtime_error("cannot open chat archive segment");
    fs::permissions(current_, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    current_bytes_ = 0;
    current_day_ = now / (24 * 3600);
}
void ChatArchive::prune(uint64_t incoming) {
    struct File { fs::path path; fs::file_time_type time; uint64_t bytes; };
    std::vector<File> files;
    uint64_t total = 0;
    const auto cutoff = file_time(options_.clock() - options_.retention);
    for (const auto& entry : fs::directory_iterator(options_.directory)) {
        if (!entry.is_regular_file() || entry.is_symlink() || !archive_name(entry.path())) continue;
        const auto time = entry.last_write_time();
        if (entry.path() != current_ && time <= cutoff) { fs::remove(entry.path()); continue; }
        const uint64_t bytes = entry.file_size();
        total += bytes;
        files.push_back({entry.path(), time, bytes});
    }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time || (a.time == b.time && a.path < b.path); });
    size_t count = files.size();
    for (const auto& file : files) {
        if (total + incoming <= options_.total_bytes && count <= options_.max_files) break;
        if (file.path == current_) continue;
        fs::remove(file.path);
        total -= file.bytes;
        --count;
    }
    if (total + incoming > options_.total_bytes || count > options_.max_files)
        throw std::runtime_error("chat archive storage budget is exhausted");
}
void ChatArchive::write(const Entry& entry) {
    const auto& message = entry.message;
    const auto line = nlohmann::json{{"id", message.id}, {"feed_id", options_.feed_id}, {"time", message.time}, {"channel", message.channel},
        {"sender", message.sender}, {"character_id", message.character_id}, {"target", message.target},
        {"target_character_id", message.target_character_id}, {"text", message.text}, {"gm", message.gm},
        {"private", entry.private_channel}, {"audience_accounts", entry.audience}}.dump() + "\n";
    if (line.size() > options_.segment_bytes) { std::lock_guard lock(mutex_); ++status_.dropped; return; }
    const auto now = options_.clock();
    if (!output_.is_open() || current_bytes_ + line.size() > options_.segment_bytes || unix_seconds(now) / (24 * 3600) != current_day_) {
        open_segment();
        // Reserve a whole segment once. Normal writes do not scan the saved history directory.
        prune(options_.segment_bytes);
    }
    output_.write(line.data(), static_cast<std::streamsize>(line.size()));
    output_.flush();
    if (!output_) throw std::runtime_error("cannot write chat archive segment");
    current_bytes_ += line.size();
    fs::last_write_time(current_, file_time(now));
    std::lock_guard lock(mutex_);
    ++status_.written;
    status_.healthy = true;
}
void ChatArchive::run() {
    bool logged_failure = false;
    for (;;) {
        Entry entry;
        bool have_entry = false;
        {
            std::unique_lock lock(mutex_);
            ready_.wait_for(lock, std::chrono::minutes(1), [this] { return stopping_ || sweep_requested_ || !queue_.empty(); });
            if (stopping_ && queue_.empty()) break;
            busy_ = true;
            sweep_requested_ = false;
            if (!queue_.empty()) {
                entry = std::move(queue_.front()); queue_.pop_front(); queue_bytes_ -= entry.bytes;
                status_.queued = queue_.size(); have_entry = true;
            }
        }
        try {
            if (fs::is_symlink(options_.directory)) throw std::runtime_error("chat archive directory is a symlink");
            fs::create_directories(options_.directory);
            fs::permissions(options_.directory, fs::perms::owner_all, fs::perm_options::replace);
            if (have_entry) write(entry);
            else {
                // A current segment has no reason to survive retention while chat is quiet.
                if (output_.is_open() && fs::last_write_time(current_) <= file_time(options_.clock() - options_.retention)) {
                    output_.close(); current_.clear(); current_bytes_ = 0;
                }
                prune();
            }
        } catch (const std::exception&) {
            { std::lock_guard lock(mutex_); status_.healthy = false; if (have_entry) ++status_.dropped; }
            if (!logged_failure) { spdlog::error("[ChatArchive] Cannot retain chat history; check the archive directory and storage budget. Live chat is unaffected."); logged_failure = true; }
            output_.close(); current_.clear(); current_bytes_ = 0;
        }
        { std::lock_guard lock(mutex_); busy_ = false; }
        drained_.notify_all();
    }
    output_.close();
    drained_.notify_all();
}

} // namespace aoc::gm_tools
