#include "features/friends/storage/friend_store.h"

#include <string>

namespace aoc::storage::pg {
namespace {

// A character row with its guild's name and when it last changed, as a friend entry shows it.
constexpr const char* kCharacter =
    "select c.id, c.name, c.level, c.class_name, coalesce(g.name, ''),"
    " cast(extract(epoch from c.updated_at) as bigint)"
    " from player.characters c"
    " left join guild.members m on m.character_id = c.id"
    " left join guild.guilds g on g.guid = m.guild";

aoc::friends::FriendCharacter character_of(const Result& rows, int row, int column = 0) {
    aoc::friends::FriendCharacter out;
    out.id = rows.text(row, column);
    out.name = rows.text(row, column + 1);
    out.level = static_cast<int32_t>(rows.integer(row, column + 2));
    out.class_name = rows.text(row, column + 3);
    out.guild_name = rows.text(row, column + 4);
    out.last_seen = rows.integer(row, column + 5);
    return out;
}

}  // namespace

std::optional<aoc::friends::FriendCharacter> FriendStore::find_by_name(const std::string& name) {
    auto session = database_.session();
    const auto rows = session.exec(std::string(kCharacter) + " where lower(c.name) = lower($1) limit 2", {name});
    // Two characters of one name in different ASCII case: neither is meant for sure.
    if (rows.rows() != 1) return std::nullopt;
    return character_of(rows, 0);
}

std::optional<aoc::friends::FriendCharacter> FriendStore::find_by_id(const std::string& id) {
    auto session = database_.session();
    const auto rows = session.exec(std::string(kCharacter) + " where c.id = $1", {id});
    if (rows.rows() != 1) return std::nullopt;
    return character_of(rows, 0);
}

std::vector<aoc::friends::FriendCharacter> FriendStore::friends_of(const std::string& id) {
    auto session = database_.session();
    const auto rows = session.exec(std::string(kCharacter) +
                                   " join player.friends f on f.friend_id = c.id where f.character_id = $1"
                                   " order by f.since, c.id", {id});
    std::vector<aoc::friends::FriendCharacter> out;
    for (int row = 0; row < rows.rows(); ++row) out.push_back(character_of(rows, row));
    return out;
}

std::vector<aoc::friends::FriendRequestRow> FriendStore::requests_to(const std::string& id, int64_t now) {
    auto session = database_.session();
    const auto rows = session.exec(std::string("select r.expires_at, r.recipient_id, s.* from player.friend_requests r"
                                               " join (") + kCharacter + ") s(id, name, level, class_name, guild, seen)"
                                   " on s.id = r.sender_id where r.recipient_id = $1 and r.expires_at > $2"
                                   " order by r.expires_at, s.id", {id, std::to_string(now)});
    std::vector<aoc::friends::FriendRequestRow> out;
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::friends::FriendRequestRow request;
        request.expires = rows.integer(row, 0);
        request.recipient_id = rows.text(row, 1);
        request.sender = character_of(rows, row, 2);
        out.push_back(std::move(request));
    }
    return out;
}

bool FriendStore::are_friends(const std::string& a, const std::string& b) {
    auto session = database_.session();
    return session.exec("select 1 from player.friends where character_id = $1 and friend_id = $2", {a, b}).rows() > 0;
}

std::optional<int64_t> FriendStore::request_expiry(const std::string& sender, const std::string& recipient) {
    auto session = database_.session();
    const auto rows = session.exec("select expires_at from player.friend_requests where sender_id = $1 and recipient_id = $2",
                                   {sender, recipient});
    if (rows.rows() != 1) return std::nullopt;
    return rows.integer(0, 0);
}

void FriendStore::add_request(const std::string& sender, const std::string& recipient, int64_t expires) {
    auto session = database_.session();
    session.exec("select player.friend_request_save($1::text, $2::text, $3::bigint)", {sender, recipient, std::to_string(expires)});
}

void FriendStore::befriend(const std::string& a, const std::string& b) {
    auto session = database_.session();
    // Migration 170: the requests between them go and both directions are written, in one call.
    session.exec("select player.befriend($1::text, $2::text)", {a, b});
}

void FriendStore::remove_request(const std::string& sender, const std::string& recipient) {
    auto session = database_.session();
    session.exec("select player.friend_request_delete($1::text, $2::text)", {sender, recipient});
}

void FriendStore::unfriend(const std::string& a, const std::string& b) {
    auto session = database_.session();
    session.exec("select player.unfriend($1::text, $2::text)", {a, b});
}

bool FriendStore::ignores_requests(const std::string& id) {
    auto session = database_.session();
    const auto rows = session.exec("select ignore_requests from player.friend_settings where character_id = $1", {id});
    return rows.rows() == 1 && rows.boolean(0, 0);
}

void FriendStore::set_ignores_requests(const std::string& id, bool ignore) {
    auto session = database_.session();
    session.exec("select player.friend_settings_save($1::text, $2::boolean)", {id, ignore ? "true" : "false"});
}

}  // namespace aoc::storage::pg
