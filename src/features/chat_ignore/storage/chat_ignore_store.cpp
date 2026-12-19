#include "features/chat_ignore/storage/chat_ignore_store.h"

#include <algorithm>

namespace aoc::storage::pg {

namespace {

std::string ascii_key(std::string name) {
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return name;
}

std::vector<std::string> names_of(Session& session, const std::string& character_id) {
    const auto rows = session.exec(
        "select name from player.chat_ignored_characters where character_id = $1 order by position", {character_id});
    std::vector<std::string> names;
    names.reserve(static_cast<size_t>(rows.rows()));
    for (int row = 0; row < rows.rows(); ++row) names.push_back(rows.text(row, 0));
    return names;
}

}  // namespace

ChatIgnoreLimitReached::ChatIgnoreLimitReached() : std::runtime_error("The character's chat ignore list is full") {}

ChatIgnoreStore::ChatIgnoreStore(Database& database) : database_(database) {}

std::vector<std::string> ChatIgnoreStore::load(const std::string& character_id) {
    auto session = database_.session();
    return names_of(session, character_id);
}

std::vector<std::string> ChatIgnoreStore::set_ignored(const std::string& character_id, const std::string& name, bool ignored) {
    if (character_id.empty() || name.empty()) throw std::invalid_argument("Chat ignore needs a character and a nonempty name");
    auto session = database_.session();
    Transaction transaction(session);
    // Every writer takes this same row before reading the list. In particular, simultaneous adds cannot each see the
    // last free place, and a character deletion cannot race an otherwise successful add into an orphaned row.
    if (!session.exec("select player.character_lock($1)", {character_id}).boolean(0, 0))
        throw DatabaseError("Chat ignore owner is not a stored character");
    const auto names = names_of(session, character_id);
    const auto key = ascii_key(name);
    const bool present = std::any_of(names.begin(), names.end(), [&](const std::string& existing) { return ascii_key(existing) == key; });
    if (ignored && !present) {
        if (names.size() >= kMaxNames) throw ChatIgnoreLimitReached();
        session.exec("select player.chat_ignore_add($1::text, $2::text)", {character_id, name});  // migration 179
    } else if (!ignored && present) {
        session.exec("select player.chat_ignore_remove($1::text, $2::text)", {character_id, key});  // migration 179
    }
    auto committed_names = names_of(session, character_id);
    transaction.commit();
    return committed_names;
}

}  // namespace aoc::storage::pg
