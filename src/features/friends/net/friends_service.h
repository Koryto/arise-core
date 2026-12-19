#pragma once
// The friends list (docs/friends.md, #191, #1754): requests, the list and the ignore switch, stored through
// IFriendRepository and shown through the SocialComponent's two fast arrays (features/friends/wire/friends_codec.h).
// GameServer fills `Hooks` with one-line forwards; every rule is here, so test_friends drives it with hooks of its own.
//
// Wire & timing invariants:
//  - Both FastArrays (`FriendsList`, `PendingFriendRequests`) chain `BaseReplicationKey` to the prior sent
//    `ArrayReplicationKey` (`-1` only on the first sync per connection), emit explicit `NumDeletes` for removed
//    ReplicationIDs, and only advance per-connection state when `send_block` succeeds.
//  - Initial login delivery and subsequent refreshes wait until `hooks_.ready(client_key)` reports that world bootstrap
//    completed and the traffic window has room (`world_bootstrap_complete && world_traffic_ready`); deferred or failed
//    sends stay dirty and flush on `tick(client_key)` with zero DB queries once clean.
//  - Our rules where retail's are not known: a request lives 7 days; a list holds at most 200 friends; a request to a
//    character who ignores friend requests is refused with the same reply as one to a name that is not there, so the
//    ignore switch cannot be probed.
//
// Threads: every call is made under the server's client_mu_.
#include "features/friends/storage/friend_repository.h"
#include "features/friends/wire/friends_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::friends {

class FriendsService {
public:
    static constexpr int64_t kRequestSeconds = 7 * 86400;
    static constexpr size_t kMaxFriends = 200;

    struct Hooks {
        std::function<int64_t()> now;                                                  // unix seconds
        /// The character the connection plays, none before it is seated.
        std::function<std::optional<std::string>(const std::string& client_key)> character_of;
        /// The connection playing that character now, none when it is offline.
        std::function<std::optional<std::string>(const std::string& character_id)> connection_of;
        /// Whether the connection is ready for SocialComponent FastArray traffic (`world_bootstrap_complete &&
        /// world_traffic_ready`). Optional: treated as true when unset.
        std::function<bool(const std::string& client_key)> ready;
        /// The SocialComponent's guid on that connection, exported (0 when it could not be).
        std::function<uint64_t(const std::string& client_key)> social_component;
        std::function<bool(const std::string& client_key, const aoc::protocol::emit::BunchWriter& block)> send_block;
        std::function<bool(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter&)> send_controller;
        std::function<void(const std::string& client_key, const std::string& text)> tell;
        /// On-screen CalloutQueueReplication notification (controller field 115). Optional.
        std::function<bool(const std::string& client_key, const aoc::protocol::emit::Callout& callout)> callout;
        /// ECharacterClass of a class name (world::archetype_number).
        std::function<uint8_t(const std::string& class_name)> archetype;
        /// Called after two characters stop being friends (for Corrupted anti-laundering ex-ally grace).
        std::function<void(const std::string& a, const std::string& b)> on_unfriend;
    };

    FriendsService(IFriendRepository& store, Hooks hooks) : store_(store), hooks_(std::move(hooks)) {}

    /// One of the six RPCs (FriendsCodec::handles); false when its parameters do not read.
    bool on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos);
    /// The connection's character entered the world: schedules its two lists (flushing immediately when ready) and
    /// notifies online friends.
    void entered(const std::string& client_key);
    /// Flushes deferred or failed FriendsList / PendingFriendRequests deltas once the connection is ready.
    /// Does zero database work when nothing is dirty.
    void tick(const std::string& client_key);
    /// It left: its friends online see it offline. Called before the connection is gone.
    void left(const std::string& client_key);

    bool send_request(const std::string& client_key, const std::string& name);
    bool accept(const std::string& client_key, const std::string& sender_name);
    bool decline(const std::string& client_key, const std::string& sender_name);
    bool remove(const std::string& client_key, const Guid& friend_guid);
    void toggle_ignore(const std::string& client_key);
    /// Whether `a` and `b` are currently friends (uses in-memory cache for online characters, falls back to store).
    bool are_friends(const std::string& a, const std::string& b) const;

private:
    struct Sent {
        std::string character_id;
        uint32_t friends_key = 0;       // 0 before initial FriendsList sync is sent
        uint32_t requests_key = 0;      // 0 before initial PendingFriendRequests sync is sent
        bool friends_dirty = false;
        bool requests_dirty = false;
        std::map<uint32_t, FriendWire> friends_items;
        std::map<uint32_t, RequestWire> requests_items;
    };

    /// Both lists of the character, to its connection when it has one (deferred if not ready or send fails).
    void refresh(const std::string& character_id, const std::string& going_offline = {});
    /// Syncs dirty lists for one connection, chaining BaseReplicationKey and emitting explicit deletes.
    void sync_connection(const std::string& client_key, const std::string& character_id,
                         const std::string& going_offline, const std::vector<FriendCharacter>* preloaded_friends);
    bool is_ready(const std::string& client_key) const { return !hooks_.ready || hooks_.ready(client_key); }
    uint32_t id_for(const std::string& owner, const std::string& other);
    void say(const std::string& client_key, const std::string& text) { if (hooks_.tell) hooks_.tell(client_key, text); }
    void notify(const std::string& client_key, const aoc::protocol::emit::Callout& callout) {
        if (hooks_.callout) hooks_.callout(client_key, callout);
    }

    IFriendRepository& store_;
    Hooks hooks_;
    std::map<std::string, Sent> sent_;                                   // by connection
    std::map<std::string, std::map<std::string, uint32_t>> item_ids_;   // owner -> other character -> replication id
    std::map<std::string, uint32_t> next_id_;
    std::map<std::string, std::set<std::string>> cached_friends_;       // online character -> current friend ids
};

}  // namespace aoc::friends
