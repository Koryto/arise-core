#include "features/gm_tools/data/chat_filter.h"
#include "features/gm_tools/data/chat_feed.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

namespace aoc::gm_tools {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr size_t kFilterFileBytes = 128 * 1024, kFilterEvents = 100;
bool white(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
std::string fold(std::string_view text) {
    std::string out;
    bool gap = false;
    for (unsigned char c : text) {
        if (white(c)) { gap = !out.empty(); continue; }
        if (gap) out += ' ';
        gap = false;
        out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    }
    return out;
}
bool word(unsigned char c) { return c >= 128 || c >= 'a' && c <= 'z' || c >= '0' && c <= '9' || c == '_'; }
bool channel_ok(std::string_view value) {
    return value == "other" || send_chat_category(value).has_value();
}
bool plain(std::string_view value, size_t maximum) {
    return !value.empty() && value.size() <= maximum && std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
bool matches(std::string_view text, std::string_view term, bool whole) {
    for (auto at = text.find(term); at != std::string_view::npos; at = text.find(term, at + 1))
        if (!whole || ((!at || !word(static_cast<unsigned char>(text[at - 1]))) &&
                       (at + term.size() == text.size() || !word(static_cast<unsigned char>(text[at + term.size()]))))) return true;
    return false;
}
uint64_t revision_of(const std::string& value) {
    uint64_t out = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), out);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) throw std::invalid_argument("revision is a decimal string");
    return out;
}
void no_symlink(const fs::path& path) { if (fs::is_symlink(fs::symlink_status(path))) throw std::runtime_error("Chat filter path cannot be a symlink"); }
}

std::vector<ChatFilter::Rule> ChatFilter::parse_rules(const Json& values, bool stored) {
    if (!values.is_array() || values.size() > kChatFilterRules) throw std::invalid_argument("At most 64 chat rules are allowed");
    std::vector<Rule> out;
    std::set<std::string> ids;
    for (const auto& value : values) {
        if (!value.is_object()) throw std::invalid_argument("A chat rule is an object");
        for (auto it = value.begin(); it != value.end(); ++it)
            if (it.key() != "id" && it.key() != "term" && it.key() != "mode" && it.key() != "action" && it.key() != "enabled" && it.key() != "channels" &&
                !(stored && it.key() == "actor_account")) throw std::invalid_argument("Unknown chat rule field");
        for (const auto* key : {"id", "term", "mode", "action"})
            if (!value.contains(key) || !value.at(key).is_string()) throw std::invalid_argument("Rule id, term, mode and action are text");
        if (!value.contains("enabled") || !value.at("enabled").is_boolean() || !value.contains("channels") || !value.at("channels").is_array())
            throw std::invalid_argument("A rule has an enabled flag and channel list");
        Rule rule;
        rule.id = value.at("id"); rule.term = value.at("term"); rule.mode = value.at("mode"); rule.action = value.at("action"); rule.enabled = value.at("enabled");
        if (rule.id.empty() || rule.id.size() > 40 || !ids.insert(rule.id).second ||
            !std::all_of(rule.id.begin(), rule.id.end(), [](unsigned char c) { return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '-' || c == '_'; }))
            throw std::invalid_argument("Rule ids are unique, 1-40 letters, digits, hyphens or underscores");
        if (!plain(rule.term, kChatFilterTermBytes) || fold(rule.term).empty() ||
            rule.mode != "word" && rule.mode != "contains" || rule.action != "block" && rule.action != "ban")
            throw std::invalid_argument("A rule needs a plain 1-80 byte term, word/contains mode and block/ban action");
        (void)Json(rule.term).dump(); // Refuse malformed UTF-8 before a rule can become active or be saved.
        rule.folded = fold(rule.term);
        if (value.at("channels").empty() || value.at("channels").size() > 7) throw std::invalid_argument("Choose 1-7 chat channels");
        for (const auto& channel : value.at("channels")) {
            if (!channel.is_string() || !channel_ok(channel.get<std::string>())) throw std::invalid_argument("Unknown chat channel");
            rule.channels.push_back(channel.get<std::string>());
        }
        std::sort(rule.channels.begin(), rule.channels.end());
        if (std::adjacent_find(rule.channels.begin(), rule.channels.end()) != rule.channels.end()) throw std::invalid_argument("A rule channel cannot be repeated");
        if (stored) rule.actor = value.value("actor_account", std::string());
        if (stored && rule.action == "ban" && chat_account_id(rule.actor).empty()) throw std::invalid_argument("A ban rule needs its activating account");
        out.push_back(std::move(rule));
    }
    return out;
}
ChatFilter::ChatFilter(fs::path directory) : directory_(std::move(directory)) {
    try {
        no_symlink(directory_);
        const auto file = directory_ / "rules.json";
        no_symlink(file);
        if (!fs::exists(file)) return;
        if (!fs::is_regular_file(file) || fs::file_size(file) > kFilterFileBytes) throw std::runtime_error("Invalid chat filter file");
#ifndef _WIN32
        const auto public_bits = fs::perms::group_all | fs::perms::others_all;
        if ((fs::status(directory_).permissions() & public_bits) != fs::perms::none ||
            (fs::status(file).permissions() & public_bits) != fs::perms::none)
            throw std::runtime_error("Chat filter configuration must be owner-only");
#endif
        std::ifstream input(file, std::ios::binary);
        const auto data = Json::parse(input);
        if (data.at("version") != 1 || !data.at("enabled").is_boolean()) throw std::runtime_error("Invalid chat filter format");
        revision_ = revision_of(data.at("revision").get<std::string>());
        auto rules = parse_rules(data.at("rules"), true);
        enabled_ = data.at("enabled"); rules_ = std::move(rules);
    } catch (const std::exception&) { loaded_healthy_ = false; }
}
Json ChatFilter::view() const {
    std::lock_guard lock(mutex_);
    Json rules = Json::array(), events = Json::array();
    for (const auto& rule : rules_) rules.push_back({{"id", rule.id}, {"term", rule.term}, {"mode", rule.mode}, {"action", rule.action}, {"enabled", rule.enabled}, {"channels", rule.channels}});
    for (const auto& event : events_) events.push_back(event);
    return {{"enabled", enabled_}, {"revision", std::to_string(revision_)}, {"rules", rules}, {"healthy", loaded_healthy_},
            {"error", loaded_healthy_ ? "" : "Saved filter rules could not be loaded; chat is blocked until an operator repairs them"},
            {"penalties_healthy", penalties_healthy_}, {"blocked", blocked_}, {"banned", banned_}, {"ban_failures", ban_failures_}, {"events", events},
            {"limits", {{"rules", kChatFilterRules}, {"term_bytes", kChatFilterTermBytes}, {"text_bytes", kChatFilterTextBytes}}},
            {"matching", "ASCII case-insensitive; Unicode literal; ASCII whitespace collapsed; word mode checks word/phrase boundaries"}};
}
std::optional<ChatFilterMatch> ChatFilter::match(std::string_view text, std::string_view channel, bool preview_disabled) const {
    if (!loaded_healthy_) return ChatFilterMatch{"", "block", ""};
    if (!enabled_ && !preview_disabled) return std::nullopt;
    const auto folded = fold(text);
    std::optional<ChatFilterMatch> found;
    for (const auto& rule : rules_) {
        if (!rule.enabled || std::find(rule.channels.begin(), rule.channels.end(), channel) == rule.channels.end() || !matches(folded, rule.folded, rule.mode == "word")) continue;
        if (!found || rule.action == "ban") found = ChatFilterMatch{rule.id, rule.action, rule.actor};
        if (rule.action == "ban") break;
    }
    return found;
}
Json ChatFilter::preview(std::string_view text, std::string_view channel) const {
    if (text.size() > kChatFilterTextBytes || !channel_ok(channel)) throw std::invalid_argument("Choose a supported channel and at most 8192 bytes of text");
    std::lock_guard lock(mutex_);
    const auto found = match(text, channel, true);
    return {{"enabled", enabled_}, {"healthy", loaded_healthy_}, {"blocked", bool(found) && (enabled_ || !loaded_healthy_)},
            {"would_block", bool(found)}, {"matched", bool(found)}, {"rule_id", found ? found->rule_id : ""},
            {"action", found ? found->action : ""}, {"revision", std::to_string(revision_)}, {"dry_run", true}};
}
bool ChatFilter::has_ban_rules(const Json& values) {
    const auto rules = parse_rules(values, false);
    return std::any_of(rules.begin(), rules.end(), [](const Rule& r) { return r.enabled && r.action == "ban"; });
}
bool ChatFilter::save(const std::string& expected_revision, bool enabled, const Json& values, const std::string& actor) {
    auto rules = parse_rules(values, false);
    const auto canonical = chat_account_id(actor);
    for (auto& rule : rules) {
        if (rule.action == "ban" && canonical.empty()) throw std::invalid_argument("Ban rules need a verified activating account");
        rule.actor = canonical;
    }
    const auto expected = revision_of(expected_revision);
    std::lock_guard lock(mutex_);
    if (expected != revision_) return false;
    if (revision_ == std::numeric_limits<uint64_t>::max()) throw std::runtime_error("Chat filter revision limit reached");
    Json stored = Json::array();
    for (const auto& rule : rules) stored.push_back({{"id", rule.id}, {"term", rule.term}, {"mode", rule.mode}, {"action", rule.action},
        {"enabled", rule.enabled}, {"channels", rule.channels}, {"actor_account", rule.actor}});
    const Json data{{"version", 1}, {"revision", std::to_string(revision_ + 1)}, {"enabled", enabled}, {"rules", stored}};
    const auto bytes = data.dump(2);
    if (bytes.size() > kFilterFileBytes) throw std::invalid_argument("Chat filter configuration exceeds its storage budget");
    no_symlink(directory_);
    fs::create_directories(directory_);
    fs::permissions(directory_, fs::perms::owner_all, fs::perm_options::replace);
    const auto file = directory_ / "rules.json", temporary = directory_ / "rules.json.tmp";
    no_symlink(file); no_symlink(temporary);
    try {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
        output << bytes << '\n'; output.close();
        fs::rename(temporary, file);
    } catch (...) { std::error_code ignored; fs::remove(temporary, ignored); throw; }
    rules_ = std::move(rules); enabled_ = enabled; loaded_healthy_ = true; ++revision_;
    return true;
}
ChatFilterDecision ChatFilter::apply(std::string_view text, std::string_view channel, const std::string& character, const Ban& ban) {
    std::optional<ChatFilterMatch> found;
    { std::lock_guard lock(mutex_); found = match(text, channel); }
    if (!found) return {};
    ChatFilterDecision out{true, found->rule_id, found->action, "blocked"};
    if (found->action == "ban") {
        try { const auto result = ban(found->actor, "Chat filter rule " + found->rule_id + " matched in " + std::string(channel));
              out.outcome = result == "ok" ? "banned" : result == "disconnect_pending" ? "blocked_disconnect_pending" : "ban_refused:" + result; }
        catch (const std::exception&) { out.outcome = "ban_unavailable"; }
    }
    std::lock_guard lock(mutex_);
    ++blocked_;
    if (found->action == "ban") {
        penalties_healthy_ = out.outcome == "banned" || out.outcome == "blocked_disconnect_pending";
        if (out.outcome == "banned") ++banned_; else if (!penalties_healthy_) ++ban_failures_;
    }
    const auto at = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    events_.push_back({{"at_ms", std::to_string(at)}, {"rule_id", out.rule_id}, {"character_id", character}, {"channel", channel}, {"outcome", out.outcome}});
    while (events_.size() > kFilterEvents) events_.pop_front();
    return out;
}
}  // namespace aoc::gm_tools
