#pragma once
// The restricted character names (migration 144, docs/gm-tools.md "Names"). The rules and the check live in SQL --
// player.fold_name, player.name_restriction and the trigger on player.characters -- so a creation, an online rename and
// an offline rename all meet the same rules; this store only lists, adds and removes them, and asks the same functions.
#include "storage/postgres/connection.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::gm_tools {

class RestrictedNamesStore {
public:
    explicit RestrictedNamesStore(storage::pg::Database& database) : database_(database) {}

    /// Every rule, newest first: {id, pattern, folded, match_kind, reason, added_by, added_at}.
    nlohmann::json list();
    /// Adds a rule; `match_kind` is "exact" or "contains". Throws std::invalid_argument for a pattern with no letters,
    /// a reason that is empty or over 200 bytes, or a rule that already exists.
    nlohmann::json add(const std::string& pattern, const std::string& match_kind, const std::string& reason,
                       const std::string& added_by);
    /// Removes a rule by id; false when there is none.
    bool remove(int64_t id);
    /// The reason `name` is refused, or nothing when no rule forbids it.
    std::optional<std::string> restriction(const std::string& name);
    /// Saved characters whose names a rule forbids now (rules added after they were made), at most `limit`.
    nlohmann::json matches(int limit = 200);

private:
    storage::pg::Database& database_;
};

}  // namespace aoc::gm_tools
