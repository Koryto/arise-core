#pragma once
#include "net/character/character_position.h"
#include "net/world_state/world_state.h"
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>

namespace aoc::net::world_state {
// Local development adapter to exercise the same API gameplay code uses.
// The server never accepts these commands over the game network. Only absolute
// edits are accepted: repeating a request cannot apply damage/spending twice.
class CharacterEditInbox {
public:
    // Starts a live teleport for the character's connected session, or
    // returns false if it has none. The inbox has no notion of connections;
    // GameServer supplies this to reach EmberspringService::teleport_player
    // on the live client, the teleport every GM command uses; it throws the
    // refusal when that session cannot take one now
    // (docs/character-state-model.md "teleport").
    using TeleportCallback = std::function<bool(const std::string& character_id,
                                                 const aoc::net::CharacterPosition&)>;
    CharacterEditInbox(WorldState& state, std::filesystem::path request, TeleportCallback teleport = {})
        : state_(state), request_(std::move(request)), teleport_(std::move(teleport)) {}
    nlohmann::json execute(const nlohmann::json& request);
    /// True when a request was there and has been answered, whatever the
    /// answer: the caller then settles every connection, because the edit
    /// may have killed or revived a character other than its own.
    bool poll();
private:
    WorldState& state_;
    std::filesystem::path request_;
    TeleportCallback teleport_;
};
}
