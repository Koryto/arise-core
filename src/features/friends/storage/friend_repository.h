#pragma once
// Friends kept across a restart (docs/friends.md): the boundary FriendsService reads and writes through, implemented by
// features/friends/storage/friend_store.h (migration 142: player.friends, player.friend_requests,
// player.friend_settings). Every write is synchronous and throws what the store throws.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::friends {

/// A character as a friend entry shows it.
struct FriendCharacter {
    std::string id;           // 32 hex digits, the FGuid
    std::string name;
    int32_t level = 1;
    std::string class_name;   // "Mage" ...
    std::string guild_name;   // "" when in none
    int64_t last_seen = 0;    // unix seconds the character's row last changed
};

struct FriendRequestRow {
    FriendCharacter sender;
    std::string recipient_id;
    int64_t expires = 0;      // unix seconds
};

class IFriendRepository {
public:
    virtual ~IFriendRepository() = default;
    /// The character of that name, any ASCII case; none when there is none.
    virtual std::optional<FriendCharacter> find_by_name(const std::string& name) = 0;
    virtual std::optional<FriendCharacter> find_by_id(const std::string& id) = 0;
    virtual std::vector<FriendCharacter> friends_of(const std::string& id) = 0;
    /// The requests sent to `id` that have not expired at `now`.
    virtual std::vector<FriendRequestRow> requests_to(const std::string& id, int64_t now) = 0;
    virtual bool are_friends(const std::string& a, const std::string& b) = 0;
    virtual std::optional<int64_t> request_expiry(const std::string& sender, const std::string& recipient) = 0;
    virtual void add_request(const std::string& sender, const std::string& recipient, int64_t expires) = 0;
    /// Takes the request (either direction) away and makes the two friends, both rows, in one transaction.
    virtual void befriend(const std::string& a, const std::string& b) = 0;
    virtual void remove_request(const std::string& sender, const std::string& recipient) = 0;
    /// Both rows go.
    virtual void unfriend(const std::string& a, const std::string& b) = 0;
    virtual bool ignores_requests(const std::string& id) = 0;
    virtual void set_ignores_requests(const std::string& id, bool ignore) = 0;
};

}  // namespace aoc::friends
