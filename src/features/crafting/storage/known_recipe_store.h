#pragma once
// A character's recipe book: the recipes it learned from recipe items, one row each in
// player.known_recipes (schema.h migration 77, docs/crafting.md "Learning a recipe").
#include "storage/postgres/connection.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class KnownRecipeStore {
public:
    explicit KnownRecipeStore(Database& database) : database_(database) {}

    /// The character's recipes in the order it learned them (the order PlayerKnownRecipeIds sends).
    std::vector<uint64_t> load(const std::string& character_id) {
        auto session = database_.session();
        const auto rows = session.exec(
            "select recipe_id from player.known_recipes where character_id = $1 order by learned_at, recipe_id",
            {character_id});
        std::vector<uint64_t> out;
        for (int row = 0; row < rows.rows(); ++row) out.push_back(static_cast<uint64_t>(rows.integer(row, 0)));
        return out;
    }

    /// Records the recipe; false when the character already knew it. Throws DatabaseError on a failed write.
    bool learn(const std::string& character_id, uint64_t recipe_id) {
        auto session = database_.session();
        return write(session, character_id, recipe_id);
    }
    /// The same statement in the caller's open transaction (a recipe item is taken and its recipe learned in one commit).
    static bool write(Session& session, const std::string& character_id, uint64_t recipe_id) {
        return session.exec("select player.known_recipe_add($1::text, $2::bigint)",  // migration 179
                            {character_id, std::to_string(static_cast<int64_t>(recipe_id))}).boolean(0, 0);
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
