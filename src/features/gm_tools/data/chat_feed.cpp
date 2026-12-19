#include "features/gm_tools/data/chat_feed.h"
#include "features/gm_tools/storage/chat_archive.h"

#include "protocol/emit/chat_message_codec.h"
#include <spdlog/fmt/chrono.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace aoc::gm_tools {
namespace {
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string bounded_line(std::string_view text, size_t budget) {
    std::string out;
    for (size_t at = 0; at < text.size();) {
        const auto c = static_cast<unsigned char>(text[at]);
        if (c < 0x80) {
            if (out.size() == budget) break;
            out += c < 32 || c == 127 ? ' ' : static_cast<char>(c);
            ++at;
            continue;
        }
        const size_t width = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
        bool valid = width && at + width <= text.size();
        for (size_t part = 1; valid && part < width; ++part)
            valid = (static_cast<unsigned char>(text[at + part]) & 0xc0) == 0x80;
        if (valid) {
            const auto second = static_cast<unsigned char>(text[at + 1]);
            valid = !(c == 0xe0 && second < 0xa0) && !(c == 0xed && second >= 0xa0) &&
                    !(c == 0xf0 && second < 0x90) && !(c == 0xf4 && second >= 0x90);
        }
        if (out.size() + (valid ? width : 3) > budget) break;
        if (valid) out.append(text.substr(at, width));
        else out += "\xef\xbf\xbd";
        at += valid ? width : 1;
    }
    return out;
}

std::string account_hex(std::string_view text) {
    if (text.size() != 32 && text.size() != 36) return {};
    std::string out;
    bool nonzero = false;
    for (size_t at = 0; at < text.size(); ++at) {
        const auto c = static_cast<unsigned char>(text[at]);
        if (text.size() == 36 && (at == 8 || at == 13 || at == 18 || at == 23)) {
            if (c != '-') return {};
        } else {
            if (!std::isxdigit(c)) return {};
            out += static_cast<char>(std::tolower(c));
            nonzero = nonzero || c != '0';
        }
    }
    return nonzero ? out : std::string();
}
}

std::optional<std::string> routed_chat_channel(uint8_t category) {
    // Existing SDK/capture-derived channel identities, chat_message_codec.h and docs/remote-players.md:364–410.
    using aoc::protocol::emit::ChatCategory;
    if (category == static_cast<uint8_t>(ChatCategory::Say)) return "say";
    if (category == static_cast<uint8_t>(ChatCategory::Shout)) return "shout";
    if (category == static_cast<uint8_t>(ChatCategory::Global)) return "global";
    if (category == static_cast<uint8_t>(ChatCategory::GuildSay)) return "guild";
    if (category == static_cast<uint8_t>(ChatCategory::GroupSay) ||
        category == static_cast<uint8_t>(ChatCategory::GroupLeaderSay) ||
        category == static_cast<uint8_t>(ChatCategory::GroupShout)) return "party";
    if (category == static_cast<uint8_t>(ChatCategory::Tell)) return "tell";
    return std::nullopt;
}

std::optional<uint8_t> send_chat_category(std::string_view channel) {
    using aoc::protocol::emit::ChatCategory;
    if (channel == "say") return static_cast<uint8_t>(ChatCategory::Say);
    if (channel == "shout") return static_cast<uint8_t>(ChatCategory::Shout);
    if (channel == "global") return static_cast<uint8_t>(ChatCategory::Global);
    if (channel == "guild") return static_cast<uint8_t>(ChatCategory::GuildSay);
    if (channel == "party") return static_cast<uint8_t>(ChatCategory::GroupSay);
    if (channel == "tell") return static_cast<uint8_t>(ChatCategory::Tell);
    return std::nullopt;
}

std::optional<std::string> chat_message_error(std::string_view text, bool gm) {
    const size_t limit = gm ? kGmChatMessageBytes : kChatMessageBytes;
    const auto begin = text.find_first_not_of(' ');
    if (begin == std::string_view::npos || text.size() > limit || bounded_line(text, limit) != text)
        return "A chat message is a nonempty UTF-8 line of at most " + std::to_string(limit) + " bytes";
    if (text[begin] == '!' || text.substr(begin) == "/sit" || text.substr(begin) == "/rest" || text.substr(begin) == "/stand")
        return "Send plain chat here; commands use their own controls";
    return std::nullopt;
}

bool same_chat_account(std::string_view first, std::string_view second) {
    const auto a = account_hex(first), b = account_hex(second);
    return !a.empty() && a == b;
}
std::string chat_account_id(std::string_view account) { return account_hex(account); }

ChatFeed::ChatFeed(size_t capacity) : capacity_(capacity) {
    if (!capacity || capacity > kChatFeedMessages) throw std::invalid_argument("chat capacity is 1-1000 messages");
    static std::atomic<uint64_t> sequence{0};
    feed_id_ = std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "-" + std::to_string(++sequence);
}

void ChatFeed::append(std::string_view channel, std::string_view character_id, std::string_view sender,
                      std::string_view text, const std::vector<std::string>& audience,
                      std::chrono::system_clock::time_point when, std::string_view target, std::string_view target_character_id, bool sender_is_gm) {
    if (!send_chat_category(channel) && channel != "announcement") return;
    const bool allow_empty_sender_id = channel == "announcement" || sender_is_gm;
    if (sender.empty() || sender.size() > 256 ||
        (character_id.empty() ? !allow_empty_sender_id : account_hex(character_id).empty()))
        return;
    // The native receiver's UTF-16 budget can exceed 512 UTF-8 bytes even for ordinary players.
    // Retaining a routed line is separate from deciding who may send it; do not clip legitimate chat in investigation history.
    auto message = bounded_line(text, kGmChatMessageBytes);
    if (message.find_first_not_of(' ') == std::string::npos) return;
    const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(when);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(when - seconds).count();
    auto utc = fmt::format("{:%Y-%m-%dT%H:%M:%S}.{:03}Z", fmt::gmtime(std::chrono::system_clock::to_time_t(when)), millis);
    auto name = bounded_line(sender, 256);
    auto target_name = channel == "tell" ? bounded_line(target, 256) : std::string();
    auto target_id = channel == "tell" && !target_character_id.empty() ? account_hex(target_character_id) : std::string();
    if (channel == "tell" && (target_name.empty() || (!target_character_id.empty() && target_id.empty()))) return;
    const bool private_channel = channel == "guild" || channel == "party" || channel == "tell";
    std::vector<std::string> accounts;
    if (private_channel) {
        for (const auto& account : audience) {
            auto id = account_hex(account);
            if (!id.empty()) accounts.push_back(std::move(id));
        }
        std::sort(accounts.begin(), accounts.end());
        accounts.erase(std::unique(accounts.begin(), accounts.end()), accounts.end());
        if (accounts.empty()) return;
    }
    size_t bytes = sizeof(Record) + utc.capacity() + name.capacity() + message.capacity() +
                   channel.size() + character_id.size() + target_name.capacity() + target_id.capacity() +
                   accounts.capacity() * sizeof(std::string);
    for (const auto& account : accounts) bytes += account.capacity();
    if (bytes > kChatFeedBytes) return;
    std::lock_guard lock(mutex_);
    messages_.push_back({{next_id_++, std::move(utc), std::string(channel), std::move(name), std::string(character_id), std::move(message),
                          std::move(target_name), std::move(target_id), sender_is_gm},
                         std::move(accounts), private_channel, bytes});
    if (archive_) archive_->enqueue(messages_.back().message, messages_.back().audience, private_channel, when);
    retained_bytes_ += bytes;
    while (messages_.size() > capacity_ || retained_bytes_ > kChatFeedBytes) {
        retained_bytes_ -= messages_.front().bytes;
        messages_.pop_front();
    }
}

ChatPage ChatFeed::read(const ChatQuery& query) {
    const auto valid_filter = [](std::string_view value) {
        return value.size() <= 128 && bounded_line(value, 128) == value;
    };
    if (!query.limit || query.limit > kChatPageMessages || !valid_filter(query.player) || !valid_filter(query.other) || !valid_filter(query.text) ||
        (!query.channel.empty() && !send_chat_category(query.channel) && query.channel != "announcement") ||
        (query.mode != "tail" && query.mode != "after" && query.mode != "before") ||
        (query.direction != "any" && query.direction != "from" && query.direction != "to") ||
        (query.mode == "before" && !query.before) || ((!query.other.empty() || query.direction != "any") && query.player.empty()))
        throw std::invalid_argument("Use listed chat filters, a page of 1-100, and names/search of at most 128 UTF-8 bytes");
    const auto player = lower(query.player), other = lower(query.other), text = lower(query.text), account = account_hex(query.account);
    std::lock_guard lock(mutex_);
    ChatPage out;
    out.feed_id = feed_id_;
    out.oldest = messages_.empty() ? next_id_ : messages_.front().message.id;
    const auto head = next_id_ - 1;
    out.lost = (query.mode == "after" && query.after && query.after < out.oldest - 1) ||
               (query.mode == "before" && query.before <= out.oldest);
    out.reset = query.mode == "after" && query.after > head;
    out.next = std::min(std::max(query.after, out.oldest - 1), head);
    std::vector<const ChatMessage*> matching;
    const auto participant = [](const ChatMessage& message, const std::string& name, bool sender) {
        return name == lower(sender ? message.sender : message.target) || name == lower(sender ? message.character_id : message.target_character_id);
    };
    for (const auto& record : messages_) {
        const auto& message = record.message;
        const bool own_private = !account.empty() && std::binary_search(record.audience.begin(), record.audience.end(), account);
        if (record.private_channel && !query.read_private && !own_private) continue;
        const bool from = !player.empty() && participant(message, player, true), to = !player.empty() && participant(message, player, false);
        if ((!query.channel.empty() && query.channel != message.channel) ||
            (!player.empty() && !(query.direction == "from" ? from : query.direction == "to" ? to : from || to)) ||
            (!other.empty() && !((from && participant(message, other, false)) || (to && participant(message, other, true)))) ||
            (!text.empty() && lower(message.text).find(text) == std::string::npos)) continue;
        matching.push_back(&message);
    }
    if (query.mode == "tail" || query.mode == "before") {
        if (query.mode == "before") std::erase_if(matching, [&](const auto* message) { return message->id >= query.before; });
        const size_t begin = matching.size() > query.limit ? matching.size() - query.limit : 0;
        for (size_t i = begin; i < matching.size(); ++i) out.messages.push_back(*matching[i]);
        out.next = head;
        out.has_older = begin != 0;
    } else {
        for (const auto* message : matching) {
            if (message->id <= out.next) continue;
            if (out.messages.size() == query.limit) { out.has_more = true; break; }
            out.messages.push_back(*message);
            out.next = message->id;
        }
        if (!out.has_more) out.next = head;
        if (!out.messages.empty()) out.has_older = std::any_of(matching.begin(), matching.end(), [&](const auto* message) {
            return message->id < out.messages.front().id;
        });
    }
    if (!out.messages.empty()) out.first = out.messages.front().id;
    return out;
}

void ChatFeed::enable_archive(const std::filesystem::path& directory, uint64_t total_bytes) {
    std::lock_guard lock(mutex_);
    if (directory.empty()) archive_.reset();
    else {
        ChatArchiveOptions options{directory};
        options.total_bytes = total_bytes;
        options.feed_id = feed_id_;
        archive_ = std::make_shared<ChatArchive>(std::move(options));
    }
}

ChatArchiveStatus ChatFeed::archive_status() const {
    std::lock_guard lock(mutex_);
    return archive_ ? archive_->status() : ChatArchiveStatus{};
}
}  // namespace aoc::gm_tools
