#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::chat_ignore {

class IChatIgnoreSink {
public:
    virtual ~IChatIgnoreSink() = default;
    // Only the current native connection whose OwnerInfo is ready for delivery.
    virtual std::optional<std::string> character(const std::string& key) = 0;
    virtual std::vector<std::string> load(const std::string& character) = 0;
    virtual std::vector<std::string> set_ignored(const std::string& character, const std::string& name, bool ignored) = 0;
    virtual bool send_list(const std::string& key, const std::vector<std::string>& names) = 0;
    virtual bool send_response(const std::string& key, bool ignored, const std::string& name) = 0;
};

// Owns character-loaded names and reliable delivery retries. The retail client
// filters field219 itself using this replicated list (docs/chat-ignore.md).
class ChatIgnore {
public:
    using Clock = std::chrono::steady_clock;
    explicit ChatIgnore(IChatIgnoreSink& sink);
    bool on_rpc(const std::string& key, uint32_t field, const uint8_t* data, size_t bytes,
                size_t position, size_t end, Clock::time_point now);
    void tick(const std::string& key, Clock::time_point now);
    void reset_delivery(const std::string& key);
    void forget(const std::string& key);

private:
    struct Response { bool ignored; std::string name; };
    struct Viewer {
        std::string character;
        bool loaded = false;
        std::vector<std::string> names;
        std::optional<std::vector<std::string>> sent;
        // Coalesce delayed notifications to the latest change; list delivery is authoritative.
        std::optional<Response> response;
        Clock::time_point retry_at{};
    };
    Viewer* restore(const std::string& key, const std::string& character, Clock::time_point now);
    void send(const std::string& key, Viewer& viewer);
    IChatIgnoreSink& sink_;
    std::map<std::string, Viewer> viewers_;
};

}  // namespace aoc::chat_ignore
