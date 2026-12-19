#include "features/players/storage/playtime_store.h"

namespace aoc::storage::pg {

std::string PlaytimeStore::array_literal(const std::vector<std::string>& ids) {
    std::string out = "{";
    for (const auto& id : ids) {
        if (out.size() > 1) out += ',';
        out += '"';
        for (const char c : id) {
            if (c == '\\' || c == '"') out += '\\';
            out += c;
        }
        out += '"';
    }
    return out + "}";
}

void PlaytimeStore::touch(const std::vector<std::string>& character_ids) {
    if (character_ids.empty()) return;
    database_.session().exec("select player.playtime_touch($1::text[])", {array_literal(character_ids)});
}

}  // namespace aoc::storage::pg
