#pragma once
// A server bot never finishes the world handshake, so login leaves
// world_bootstrap_complete false (game_server.cpp TestPlayerRelay::login).
// That flag is what a real player's population views and story-quest recount
// wait on. A bot standing in the world should see the creatures a player at
// that spot would, and its bags should be recounted. Foliage, gatherables and
// the rest still wait on the handshake.

#include <cstdint>

namespace aoc::net {

// The facts the population tick already has on a connection, and nothing else.
struct SeatedConnection {
    bool phase_connected = false;
    bool world_bootstrap_complete = false;
    bool bot = false;
    bool has_position = false;
};

// Who the population tick scans. A real player must have finished the
// handshake. A server bot never does, but a seated bot with a position is
// scanned the same way: the range rules are unchanged.
inline bool population_views_due(const SeatedConnection& cs) {
    return cs.phase_connected && cs.has_position && (cs.world_bootstrap_complete || cs.bot);
}

// Who the story-quest heartbeat runs for. The three-second recount of what
// the bags hold lives inside it, so a bot whose world is not marked ready
// never moves a Collect count.
inline bool story_recount_due(bool world_bootstrap_complete, bool bot) {
    return world_bootstrap_complete || bot;
}

}  // namespace aoc::net
