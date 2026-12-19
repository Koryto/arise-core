#pragma once
// What the bots of net/test_player.h ask of the server beyond a login: what a bot was sent, whether it is shown the
// characters around it, the rules every character must keep, and what a fighting bot senses and where it steps.
//
// Its own interface, not more methods on `ITestPlayerSink`: the server's side of it (`GameServer::BotSinkRelay`) is then
// one block in game_server.h, behind `#if AOC_DEV_TOOLS`, and a live build has none of it.
#include "net/bot_fight.h"
#include "net/bot_invariants.h"
#include "net/bot_outbox.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class IBotSink {
public:
    virtual ~IBotSink() = default;
    /// The newest `last` datagrams this bot's client would have been sent, as `[BotSeen]` lines, oldest first
    /// (net/bot_outbox.h).
    virtual std::vector<std::string> seen(const std::string& name, size_t last) = 0;
    /// Whether the bot `client_key` is shown the characters around it from now on (`ClientState::bot_watches`).
    /// False when there is no such bot.
    virtual bool watch(const std::string& client_key, bool on) = 0;
    /// A load test's bot (`!bot swarm`): shown the characters around it, streamed the world a real client is (the
    /// creatures, the plants, the nodes), every send acknowledged at its upkeep, nothing kept for `!bot seen`. By
    /// default a watch alone.
    virtual bool stream(const std::string& client_key) { return watch(client_key, true); }
    /// One pass of the rules every character must keep (net/bot_invariants.h), over every character in the
    /// world; the breaks go to the log. Run on each upkeep pass while a bot is logged in.
    virtual void check_invariants() = 0;
    /// The `[Invariants]` line: checks, breaks said, breaks still open.
    virtual std::string invariants_summary() = 0;
    /// What the bot `client_key` can tell about itself and the creature `target` ("nearest": the nearest
    /// living creature that is not on its side; else a placement id, "gm-3"), for a fight (net/bot_fight.h).
    /// Nothing when the bot is not standing in the world.
    virtual std::optional<BotSense> sense(const std::string& client_key, const std::string& target) = 0;
    /// Moves the bot up to `max_cm` toward (x, y) on the ground and faces it there. False when it did not move.
    virtual bool step_toward(const std::string& client_key, double x, double y, double max_cm) = 0;
    /// One order (`BotOrder`'s own JSON shape, net/bot_orders.h), run through the same dispatch the `bot_inbox` files
    /// use (`BotOrders::answer`): `!bot <verb> <name> ...` builds this from the chat words. `{"id", "accepted": true,
    /// "summary"}` or `{"id", "accepted": false, "reason"}`.
    virtual nlohmann::json order(const nlohmann::json& asked) = 0;
    /// One row of `BotOrders::status_json` for `name`: `!bot status`. Empty when no such bot is logged in.
    virtual nlohmann::json status(const std::string& name) = 0;
};

}  // namespace aoc::net
