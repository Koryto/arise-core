#pragma once
// Structured chat retained for staff tools, independently of the process log.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::gm_tools {

// Operator-facing memory/page/input budgets, not client protocol limits.
inline constexpr size_t kChatFeedMessages = 1000;
inline constexpr size_t kChatMessageBytes = 512;
inline constexpr size_t kGmChatMessageBytes = 8192; // operator transport budget; ordinary chat keeps its existing limit
inline constexpr size_t kChatPageMessages = 100;
inline constexpr size_t kChatFeedBytes = 8 * 1024 * 1024; // includes retained private audiences

struct ChatMessage {
    uint64_t id = 0;
    std::string time, channel, sender, character_id, text, target, target_character_id;
    bool gm = false;
};
struct ChatQuery {
    uint64_t after = 0;
    size_t limit = 50;
    std::string channel, player, text;
    std::string account;  // server-verified caller only; never a browser parameter
    bool read_private = false;
    std::string mode = "after", direction = "any", other;
    uint64_t before = 0;
};
struct ChatPage {
    std::vector<ChatMessage> messages;
    uint64_t next = 0, oldest = 0;
    bool lost = false;
    uint64_t first = 0;
    bool has_more = false, has_older = false, reset = false;
    std::string feed_id;
};
struct ChatDelivery {
    bool accepted = false, echo_sent = false;
    size_t reached = 0;
    std::string code, error;
};

std::optional<std::string> routed_chat_channel(uint8_t category);
std::optional<uint8_t> send_chat_category(std::string_view channel);
std::optional<std::string> chat_message_error(std::string_view text, bool gm = false);
bool same_chat_account(std::string_view first, std::string_view second);
std::string chat_account_id(std::string_view account);

class ChatArchive;
struct ChatArchiveStatus {
    bool enabled = false, healthy = true;
    uint64_t written = 0, dropped = 0;
    uint64_t max_bytes = 0;
    size_t queued = 0;
};
class ChatFeed {
public:
    explicit ChatFeed(size_t capacity = kChatFeedMessages);
    // Private audience is server-owned, from the sender and successfully queued recipients.
    void append(std::string_view channel, std::string_view character_id, std::string_view sender,
                std::string_view text, const std::vector<std::string>& audience = {},
                std::chrono::system_clock::time_point when = std::chrono::system_clock::now(),
                std::string_view target = {}, std::string_view target_character_id = {}, bool sender_is_gm = false);
    ChatPage read(const ChatQuery& query);
    void enable_archive(const std::filesystem::path& directory, uint64_t total_bytes = 512 * 1024 * 1024);
    ChatArchiveStatus archive_status() const;
private:
    size_t capacity_;
    uint64_t next_id_ = 1;
    std::string feed_id_;
    struct Record { ChatMessage message; std::vector<std::string> audience; bool private_channel = false; size_t bytes = 0; };
    std::deque<Record> messages_;
    size_t retained_bytes_ = 0;
    mutable std::mutex mutex_;
    std::shared_ptr<ChatArchive> archive_;
};

}  // namespace aoc::gm_tools
