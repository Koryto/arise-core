#pragma once
// Account-wide in-game chat ban rules, duration parsing, formatting, and O(1) in-memory registry.
// Persisted in account.chat_bans (migration 219) via GmChatBanStore; enforced on deliver_player_chat
// with zero database queries on the chat hot path.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aoc::gm_tools {

inline constexpr uint32_t kMaxChatBanMinutes = 525600;  // 1 year

struct ChatBanEntry {
    std::string account_id;        // canonical lowercase UUID (or normalized 32-hex)
    std::string username;          // account username (optional, for listing)
    std::string characters;        // comma-separated character names (optional, for listing)
    std::string reason;
    std::string actor;
    int64_t created_epoch = 0;
    std::optional<int64_t> until_epoch;  // nullopt = permanent

    bool is_active(int64_t now_epoch) const {
        return !until_epoch || *until_epoch > now_epoch;
    }
};

/// Normalizes an account id (dashed UUID or 32-hex) into lowercase compact 32-hex for O(1) lookup,
/// matching `aoc::gm_tools::same_chat_account` across dashed and undashed representations.
inline std::string normalize_chatban_account(std::string_view raw) {
    std::string out;
    out.reserve(32);
    for (const char c : raw) {
        if (c == '-') continue;
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F'))
            out.push_back(static_cast<char>(std::tolower(u)));
        else
            return {};
    }
    return out.size() == 32 ? out : std::string{};
}

/// Parses a GM chatban duration token into minutes (0 = permanent, 1..kMaxChatBanMinutes = timed).
/// Accepts: "perm", "permanent", "0", plain minutes ("30"), or suffixed units ("15m", "2h", "7d", "1w").
inline std::optional<uint32_t> parse_chatban_duration_minutes(std::string_view token) {
    while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front()))) token.remove_prefix(1);
    while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back()))) token.remove_suffix(1);
    if (token.empty()) return std::nullopt;

    std::string lowered;
    lowered.reserve(token.size());
    for (const char c : token) lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    if (lowered == "perm" || lowered == "permanent" || lowered == "forever" || lowered == "0") return 0u;

    size_t digits_end = 0;
    while (digits_end < lowered.size() && std::isdigit(static_cast<unsigned char>(lowered[digits_end])))
        ++digits_end;
    if (digits_end == 0) return std::nullopt;

    uint64_t value = 0;
    const auto [ptr, ec] = std::from_chars(lowered.data(), lowered.data() + digits_end, value);
    if (ec != std::errc{} || ptr != lowered.data() + digits_end || value == 0) return std::nullopt;

    const std::string_view unit(lowered.data() + digits_end, lowered.size() - digits_end);
    uint64_t mult = 1;
    if (unit.empty() || unit == "m" || unit == "min" || unit == "mins") mult = 1;
    else if (unit == "h" || unit == "hr" || unit == "hrs" || unit == "hour" || unit == "hours") mult = 60;
    else if (unit == "d" || unit == "day" || unit == "days") mult = 1440;
    else if (unit == "w" || unit == "wk" || unit == "week" || unit == "weeks") mult = 10080;
    else return std::nullopt;

    if (value > static_cast<uint64_t>(kMaxChatBanMinutes) / mult) return std::nullopt;
    const uint64_t total = value * mult;
    if (total == 0 || total > kMaxChatBanMinutes) return std::nullopt;
    return static_cast<uint32_t>(total);
}

inline std::string format_chatban_duration_minutes(uint32_t minutes) {
    if (minutes == 0) return "permanent";
    const uint32_t days = minutes / 1440;
    const uint32_t hours = (minutes % 1440) / 60;
    const uint32_t mins = minutes % 60;
    std::string out;
    if (days > 0) out += std::to_string(days) + "d";
    if (hours > 0) {
        if (!out.empty()) out += " ";
        out += std::to_string(hours) + "h";
    }
    if (mins > 0 || out.empty()) {
        if (!out.empty()) out += " ";
        out += std::to_string(mins) + "m";
    }
    return out;
}

inline std::string format_chatban_remaining(std::optional<int64_t> until_epoch, int64_t now_epoch) {
    if (!until_epoch) return "permanent";
    const int64_t rem = *until_epoch - now_epoch;
    if (rem <= 0) return "expired";
    if (rem < 60) return "<1m";
    const uint32_t mins = static_cast<uint32_t>((rem + 59) / 60);
    return format_chatban_duration_minutes(mins);
}

inline std::string format_chatban_notice(const ChatBanEntry& ban, int64_t now_epoch) {
    std::string out = ban.until_epoch
        ? ("You are chat-banned (remaining: " + format_chatban_remaining(ban.until_epoch, now_epoch) + ").")
        : "You are permanently chat-banned.";
    if (!ban.reason.empty()) out += " Reason: " + ban.reason;
    return out;
}

/// Thread-safe in-memory cache of active account-wide chat bans.
class ChatBanRegistry {
public:
    void replace_all(std::vector<ChatBanEntry> entries) {
        std::lock_guard<std::mutex> lock(mu_);
        by_account_.clear();
        for (auto& e : entries) {
            const auto key = normalize_chatban_account(e.account_id);
            if (!key.empty()) by_account_[key] = std::move(e);
        }
    }

    void set(ChatBanEntry entry) {
        const auto key = normalize_chatban_account(entry.account_id);
        if (key.empty()) return;
        std::lock_guard<std::mutex> lock(mu_);
        by_account_[key] = std::move(entry);
    }

    bool clear(std::string_view account_id) {
        const auto key = normalize_chatban_account(account_id);
        if (key.empty()) return false;
        std::lock_guard<std::mutex> lock(mu_);
        return by_account_.erase(key) > 0;
    }

    std::optional<ChatBanEntry> active(std::string_view account_id, int64_t now_epoch) {
        const auto key = normalize_chatban_account(account_id);
        if (key.empty()) return std::nullopt;
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = by_account_.find(key);
        if (it == by_account_.end()) return std::nullopt;
        if (!it->second.is_active(now_epoch)) {
            by_account_.erase(it);
            return std::nullopt;
        }
        return it->second;
    }

    std::vector<ChatBanEntry> list_active(int64_t now_epoch) {
        std::lock_guard<std::mutex> lock(mu_);
        std::vector<ChatBanEntry> out;
        for (auto it = by_account_.begin(); it != by_account_.end();) {
            if (!it->second.is_active(now_epoch)) {
                it = by_account_.erase(it);
            } else {
                out.push_back(it->second);
                ++it;
            }
        }
        std::sort(out.begin(), out.end(), [](const ChatBanEntry& a, const ChatBanEntry& b) {
            if (a.created_epoch != b.created_epoch) return a.created_epoch > b.created_epoch;
            return a.account_id < b.account_id;
        });
        return out;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mu_);
        return by_account_.size();
    }

private:
    mutable std::mutex mu_;
    std::unordered_map<std::string, ChatBanEntry> by_account_;
};

}  // namespace aoc::gm_tools
