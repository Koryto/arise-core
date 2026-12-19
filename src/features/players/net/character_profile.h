#pragma once
// What a connection shows about the character it plays: its name, its class and the customization it chose, read ONCE from the
// stored row of the character id its entry ticket named (cs.char_id, set by the handshake from the ticket), never from "the
// character somebody picked last". Two players entering at the same time each get their own, because nothing here is shared:
// the slot lives in the connection's ClientState (docs/accounts.md, "Characters"; docs/account-identity.md).
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::storage::pg {
class CharacterStore;
}

namespace aoc::players {

struct ConnectionProfile {
    std::string name;                ///< characters.name; empty when the connection has no stored character
    uint64_t archetype_id = 0;       ///< characters.archetype_id (the class), 0 when unknown
    std::string customization_json;  ///< the appearance JSON out of the creation blob (create_info_of), empty when none
};

/// The profile of the stored character `character_id`, or nullopt when there is no such character. Two statements
/// (CharacterStore::find and create_info_of). Throws on a database error: the caller decides what a failure means.
std::optional<ConnectionProfile> profile_of(const storage::pg::CharacterStore& store, const std::string& character_id);

/// One connection's profile, resolved on first use and kept (the slot is a member of ClientState). The key is the character
/// id the profile was read for: a record reused by a new connection with another character reads again, and the same character
/// never reads twice. Not thread-safe by itself: ClientState is only touched under GameServer's client_mu_.
class ProfileSlot {
public:
    /// The profile of `character_id` (empty id or no stored row: an empty profile, which is kept; the lobby only hands out
    /// tickets for characters that exist). A database error is logged, answered with an empty profile and NOT kept, so the
    /// next call reads again.
    const ConnectionProfile& of(const std::string& character_id, const storage::pg::CharacterStore& store);

private:
    ConnectionProfile value_;
    std::string for_character_;
    bool loaded_ = false;
};

}  // namespace aoc::players
