#pragma once
#include <nlohmann/json.hpp>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::gm_tools {

// Administrative budgets, not wire limits. Matching is literal and bounded; no operator regex runs on the game thread.
inline constexpr size_t kChatFilterRules = 64, kChatFilterTermBytes = 80, kChatFilterTextBytes = 8192;
struct ChatFilterMatch { std::string rule_id, action, actor; };
struct ChatFilterDecision { bool blocked = false; std::string rule_id, action, outcome; };
class ChatFilter {
public:
    using Ban = std::function<std::string(const std::string& actor, const std::string& reason)>;
    explicit ChatFilter(std::filesystem::path directory);
    nlohmann::json view() const;
    nlohmann::json preview(std::string_view text, std::string_view channel) const;
    // The API derives actor from its verified scope. Rules supplied by a caller may never contain an actor field.
    bool save(const std::string& expected_revision, bool enabled, const nlohmann::json& rules, const std::string& actor);
    static bool has_ban_rules(const nlohmann::json& rules);
    ChatFilterDecision apply(std::string_view text, std::string_view channel, const std::string& character, const Ban& ban);
private:
    struct Rule { std::string id, term, folded, mode, action, actor; bool enabled = true; std::vector<std::string> channels; };
    static std::vector<Rule> parse_rules(const nlohmann::json& rules, bool stored);
    std::optional<ChatFilterMatch> match(std::string_view text, std::string_view channel, bool preview_disabled = false) const;
    std::filesystem::path directory_;
    uint64_t revision_ = 0;
    bool enabled_ = false, loaded_healthy_ = true, penalties_healthy_ = true;
    uint64_t blocked_ = 0, banned_ = 0, ban_failures_ = 0;
    std::vector<Rule> rules_;
    std::deque<nlohmann::json> events_;
    mutable std::mutex mutex_;
};
}  // namespace aoc::gm_tools
