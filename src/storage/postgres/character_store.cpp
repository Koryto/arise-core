#include "storage/postgres/character_store.h"

namespace aoc::storage::pg {

void CharacterStore::save_name(const std::string& id, const std::string& name) {
    if (!valid_character_name(name)) throw std::invalid_argument("A name is 1-32 bytes without controls or leading/trailing spaces");
    try {
        auto session = database_.session();
        const auto renamed = session.exec("select player.character_rename($1, $2)", {id, name});
        if (!renamed.boolean(0, 0)) throw std::invalid_argument("No saved character to rename");
    } catch (const DatabaseError& error) {
        // Migration74's characters_name index is (world_id,lower(name)). Two concurrent renames/creates
        // cannot both claim the same name; the failed write leaves both the stored and live identity unchanged.
        if (error.is("23505")) throw std::invalid_argument("That character name is already in use in this world");
        // Migration 144's trigger: a name a restricted-name rule forbids (player.name_restriction), whatever path wrote it.
        if (error.is("AR001")) throw std::invalid_argument("That name is restricted and cannot be used");
        throw;
    }
}

}  // namespace aoc::storage::pg
