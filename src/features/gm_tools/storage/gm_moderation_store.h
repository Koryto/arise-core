#pragma once
#include "storage/postgres/connection.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::gm_tools {

// Account ids and roles stay in Postgres. Only the checked moderation function
// can change status; the game-server role cannot write account tables.
class GmModerationStore {
public:
    explicit GmModerationStore(storage::pg::Database& database);
    std::string moderate(const std::string& actor, const std::string& target,
                         const std::string& status, uint32_t minutes, const std::string& reason);
    std::string moderate_as_account(const std::string& actor_account, const std::string& target,
                                    const std::string& status, uint32_t minutes, const std::string& reason);
    std::vector<std::string> account_characters(const std::string& target);
private:
    storage::pg::Database& database_;
};

}  // namespace aoc::gm_tools
