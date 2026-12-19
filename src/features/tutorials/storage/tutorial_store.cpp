#include "features/tutorials/storage/tutorial_store.h"
#include "features/tutorials/net/tutorials.h"
#include <stdexcept>

namespace aoc::tutorials {
namespace pg = aoc::storage::pg;
namespace {
std::vector<int64_t> read(pg::Session& session, const std::string& character) {
    const auto rows = session.exec("select ftue_id from player.character_completed_ftues where character_id = $1 order by completed_order",
                                   {character});
    std::vector<int64_t> ids;
    for (int i = 0; i < rows.rows(); ++i) ids.push_back(rows.integer(i, 0));
    return ids;
}
}
TutorialStore::TutorialStore(pg::Database& database) : database_(database) {}
std::vector<int64_t> TutorialStore::load(const std::string& character) {
    if (character.empty()) throw std::invalid_argument("tutorials need a character");
    auto session = database_.session();
    return read(session, character);
}
std::vector<int64_t> TutorialStore::complete(const std::string& character, const std::vector<int64_t>& ids) {
    if (character.empty() || ids.size() > kMaxCompleted) throw std::invalid_argument("invalid tutorial report");
    auto session = database_.session();
    pg::Transaction transaction(session);
    // Serialize all writers of this character, including two connections that read the same earlier list.
    if (!session.exec("select player.character_lock($1)", {character}).boolean(0, 0))
        throw std::invalid_argument("tutorial character does not exist");
    const auto before = read(session, character);
    const auto after = completed_tutorials(before, ids);
    if (after.size() > before.size()) {
        // Migration 179: player.ftues_insert, the new ones in one call with their report order.
        std::string ids_text = "{", orders = "{";
        for (size_t i = before.size(); i < after.size(); ++i) {
            if (i > before.size()) { ids_text += ','; orders += ','; }
            ids_text += std::to_string(after[i]);
            orders += std::to_string(i);
        }
        session.exec("select player.ftues_insert($1::text, $2::bigint[], $3::integer[])", {character, ids_text + "}", orders + "}"});
    }
    transaction.commit();
    return after;
}
}
