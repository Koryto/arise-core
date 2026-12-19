#pragma once
// player.friends, player.friend_requests and player.friend_settings (migration 142; docs/friends.md). Written through the player.friend* functions of migration 170; the reads are selects.
#include "features/friends/storage/friend_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class FriendStore final : public aoc::friends::IFriendRepository {
public:
    explicit FriendStore(Database& database) : database_(database) {}

    std::optional<aoc::friends::FriendCharacter> find_by_name(const std::string& name) override;
    std::optional<aoc::friends::FriendCharacter> find_by_id(const std::string& id) override;
    std::vector<aoc::friends::FriendCharacter> friends_of(const std::string& id) override;
    std::vector<aoc::friends::FriendRequestRow> requests_to(const std::string& id, int64_t now) override;
    bool are_friends(const std::string& a, const std::string& b) override;
    std::optional<int64_t> request_expiry(const std::string& sender, const std::string& recipient) override;
    void add_request(const std::string& sender, const std::string& recipient, int64_t expires) override;
    void befriend(const std::string& a, const std::string& b) override;
    void remove_request(const std::string& sender, const std::string& recipient) override;
    void unfriend(const std::string& a, const std::string& b) override;
    bool ignores_requests(const std::string& id) override;
    void set_ignores_requests(const std::string& id, bool ignore) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
