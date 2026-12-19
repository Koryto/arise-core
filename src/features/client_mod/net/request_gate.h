#pragma once
// The mod channel's rate limit (docs/mod-protocol.md "Rate"): one request per connection within kMinGapMs, for every request
// the channel carries. The mod queues its requests 500 ms apart (arise-core-mod's core.lua), so only a client that floods
// the channel meets it; without it each request costs a reply and an info line in the log.
#include <cstdint>
#include <map>
#include <string>

namespace aoc::client_mod {

class RequestGate {
public:
    static constexpr int64_t kMinGapMs = 250;

    /// True when `client_key` may be answered at `now_ms` (a monotonic clock). A refused request does not move the window.
    bool admit(const std::string& client_key, int64_t now_ms) {
        const auto last = last_ms_.find(client_key);
        if (last != last_ms_.end() && now_ms - last->second < kMinGapMs) return false;
        last_ms_[client_key] = now_ms;
        return true;
    }
    /// The connection is gone.
    void forget(const std::string& client_key) { last_ms_.erase(client_key); }

private:
    std::map<std::string, int64_t> last_ms_;  // client key -> the clock of its last admitted request
};

}  // namespace aoc::client_mod
