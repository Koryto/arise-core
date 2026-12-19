#include "features/gm_tools/storage/restricted_names_store.h"

#include <algorithm>
#include <stdexcept>

namespace aoc::gm_tools {
namespace {
using Json = nlohmann::json;
bool plain(const std::string& text, size_t maximum) {
    return !text.empty() && text.size() <= maximum &&
           std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
}  // namespace

Json RestrictedNamesStore::list() {
    auto session = database_.session();
    const auto rows = session.exec(
        "select coalesce(jsonb_agg(jsonb_build_object('id', id, 'pattern', pattern, 'folded', folded, 'match_kind', match_kind,"
        " 'reason', reason, 'added_by', added_by, 'added_at', added_at) order by id desc), '[]'::jsonb)"
        " from player.restricted_names");
    return Json::parse(rows.text(0, 0));
}

Json RestrictedNamesStore::add(const std::string& pattern, const std::string& match_kind, const std::string& reason,
                               const std::string& added_by) {
    if (match_kind != "exact" && match_kind != "contains") throw std::invalid_argument("A rule is exact or contains");
    if (!plain(pattern, 64)) throw std::invalid_argument("A name pattern is 1-64 plain characters");
    if (!plain(reason, 200)) throw std::invalid_argument("Give a plain reason of at most 200 bytes");
    auto session = database_.session();
    const auto folded = session.exec("select player.fold_name($1)", {pattern}).text(0, 0);
    if (folded.empty()) throw std::invalid_argument("A name pattern needs at least one letter");
    try {
        const auto rows = session.exec(
            "select player.restricted_name_add($1::text, $2::text, $3::text, $4::text, $5::text)",  // migration 179
            {pattern, folded, match_kind, reason, added_by.substr(0, 64)});
        return Json::parse(rows.text(0, 0));
    } catch (const storage::pg::DatabaseError& error) {
        if (error.is("23505")) throw std::invalid_argument("That rule already exists");
        throw;
    }
}

bool RestrictedNamesStore::remove(int64_t id) {
    auto session = database_.session();
    return session.exec("select player.restricted_name_delete($1::bigint)", {std::to_string(id)}).boolean(0, 0);  // migration 179
}

std::optional<std::string> RestrictedNamesStore::restriction(const std::string& name) {
    auto session = database_.session();
    const auto rows = session.exec("select player.name_restriction($1)", {name});
    if (rows.empty() || rows.null(0, 0)) return std::nullopt;
    return rows.text(0, 0);
}

Json RestrictedNamesStore::matches(int limit) {
    limit = std::clamp(limit, 1, 500);
    auto session = database_.session();
    const auto rows = session.exec(
        "select coalesce(jsonb_agg(jsonb_build_object('character_id', m.id, 'name', m.name, 'world_id', m.world_id,"
        " 'reason', m.reason) order by m.name), '[]'::jsonb)"
        " from (select x.* from (select c.id, c.name, c.world_id, player.name_restriction(c.name) as reason"
        "       from player.characters c where not c.game_master) x"
        "       where x.reason is not null order by x.name limit $1::integer) m",
        {std::to_string(limit)});
    return Json::parse(rows.text(0, 0));
}

}  // namespace aoc::gm_tools
