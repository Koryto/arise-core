#pragma once
// Per-connection tutorial progress and retry state. Calls run under GameServer's client lock on its serialized paths.
// The sink outlives the service; it supplies the current character and commits progress before any publication.
// No socket or connection is retained. forget() ends a connection's delivery state; durable progress stays in the store.
#include "features/tutorials/wire/tutorial_codec.h"
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::tutorials {
struct TutorialPlayer {
    std::string character;
    aoc::protocol::emit::FIntrepidNetworkGUID component, controller;
};
class ITutorialSink {
public:
    virtual ~ITutorialSink() = default;
    virtual std::optional<TutorialPlayer> player(const std::string& key) = 0;
    virtual std::vector<int64_t> load(const std::string& character) = 0;
    // Appends under a character lock, returns the authoritative ordered list only after COMMIT; throws on failure.
    virtual std::vector<int64_t> complete(const std::string& character, const std::vector<int64_t>& ids) = 0;
    virtual bool export_component(const std::string& key, const aoc::protocol::emit::BunchWriter& exports) = 0;
    virtual bool send_component(const std::string& key, const aoc::protocol::emit::BunchWriter& block) = 0;
};
class Tutorials {
public:
    using Clock = std::chrono::steady_clock;
    explicit Tutorials(ITutorialSink& sink);
    void tick(const std::string& key, Clock::time_point now);
    bool on_block(const std::string& key, const uint8_t* data, size_t bytes, size_t pos, size_t end, Clock::time_point now);
    // A component must be exported again; keep this character's loaded progress and uncommitted reports.
    void reset_delivery(const std::string& key);
    void forget(const std::string& key);
private:
    struct Viewer {
        std::string character;
        bool loaded = false, exported = false;
        std::vector<int64_t> completed, pending;
        std::optional<std::vector<int64_t>> sent;
        Clock::time_point retry_at{};
    };
    Viewer* restore(const std::string& key, const TutorialPlayer& player, Clock::time_point now);
    void flush(Viewer& viewer, Clock::time_point now);
    void send(const std::string& key, const TutorialPlayer& player, Viewer& viewer);
    ITutorialSink& sink_;
    std::map<std::string, Viewer> viewers_;
};
// Positive, unique ids, preserving first report order. Throws if the resulting list would exceed our budget.
std::vector<int64_t> completed_tutorials(const std::vector<int64_t>& before, const std::vector<int64_t>& reported);
}
