#pragma once
// What a test bot's client would have been sent.
//
// A player bot (net/test_player.h) has no socket: `send_to_client_impl`
// (game_server_receive.inl) used to drop every datagram addressed to one,
// so nothing the server SENDS because of a bot -- the confirmation of its
// cast, its cooldown, an effect going on its pawn, another character's
// body opening on its view -- could be checked without a game client.
// The outbox keeps the last `kKeep` of them per bot instead, each as
// `describe_outgoing_bunches` words it (net/connection/outgoing_packet.h),
// and `!bot seen <name> [n]` writes them to the log as `[BotSeen]` lines.
//
// How a datagram is known to be a bot's: every bot's `sockaddr_in` keeps
// family 0 (`has_socket` false, so nothing is ever sent to it), and its
// `sin_port` carries the tag `open` hands out -- the choke point has only
// the address to go by. A tag is never 0, so a zeroed address that is not
// a bot's is recorded nowhere.
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

struct BotSeen {
    uint64_t n = 0;      // this bot's send count, from 1
    double t = 0;        // seconds since the Unix epoch
    size_t len = 0;      // the datagram's bytes
    std::string what;    // the bunches it carried, in words
};

class BotOutbox {
public:
    /// How many sends are kept per bot; older ones are counted, not kept.
    static constexpr size_t kKeep = 200;

    /// The tag for this bot's address (1 and up; the lowest one free). A
    /// second `open` of a name still open empties its box and keeps its tag.
    uint16_t open(const std::string& name) {
        std::lock_guard<std::mutex> lock(mu_);
        if (const auto it = tags_.find(name); it != tags_.end()) {
            boxes_[it->second] = Box{};
            return it->second;
        }
        uint16_t tag = 1;
        while (boxes_.count(tag)) ++tag;
        tags_[name] = tag;
        boxes_[tag] = Box{};
        return tag;
    }

    void close(const std::string& name) {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = tags_.find(name);
        if (it == tags_.end()) return;
        boxes_.erase(it->second);
        tags_.erase(it);
    }

    /// One datagram addressed to the bot of this tag. A tag nobody holds
    /// (0, or a bot since logged out) is not recorded.
    void record(uint16_t tag, double t, size_t len, std::string what) {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = boxes_.find(tag);
        if (it == boxes_.end()) return;
        auto& box = it->second;
        box.kept.push_back(BotSeen{++box.total, t, len, std::move(what)});
        if (box.kept.size() > kKeep) box.kept.pop_front();
    }

    /// One datagram with no bunch in it (a keepalive or an acknowledgement): counted, not kept. A bot is sent
    /// about nine of these a second, and kept they pushed every open and cast out of the box within twenty
    /// seconds.
    void quiet(uint16_t tag) {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = boxes_.find(tag);
        if (it != boxes_.end()) ++it->second.quiet;
    }

    /// The bunch-less datagrams sent to this bot since its login.
    uint64_t quiet_count(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = tags_.find(name);
        return it == tags_.end() ? 0 : boxes_.at(it->second).quiet;
    }

    /// The newest `last` sends to this bot, oldest first; nothing for a
    /// name with no box.
    std::vector<BotSeen> seen(const std::string& name, size_t last) const {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = tags_.find(name);
        if (it == tags_.end()) return {};
        const auto& kept = boxes_.at(it->second).kept;
        const size_t from = kept.size() > last ? kept.size() - last : 0;
        return {kept.begin() + static_cast<std::ptrdiff_t>(from), kept.end()};
    }

    /// Every send to this bot since its login, kept or not.
    uint64_t total(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = tags_.find(name);
        return it == tags_.end() ? 0 : boxes_.at(it->second).total;
    }

    /// `[BotSeen] <name> #<n> len=<bytes>: <what>`
    static std::string line(const std::string& name, const BotSeen& seen) {
        return "[BotSeen] " + name + " #" + std::to_string(seen.n) + " len=" + std::to_string(seen.len) + ": " + seen.what;
    }

private:
    struct Box {
        uint64_t total = 0;
        uint64_t quiet = 0;
        std::deque<BotSeen> kept;
    };
    mutable std::mutex mu_;
    std::map<std::string, uint16_t> tags_;
    std::map<uint16_t, Box> boxes_;
};

}  // namespace aoc::net