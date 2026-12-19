#pragma once
#include "features/gm_tools/data/chat_ban.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::gm_tools {

struct ChatBanMutationResult {
    std::string outcome;        // "ok", "forbidden", "none", "protected", "not_banned"
    std::string account_id;
    std::string character_name;
    std::optional<int64_t> until_epoch;
    std::string reason;
};

// Parameterized calls to migration 219's account.gm_chatban_* security definer functions.
// The game-server role never writes account.chat_bans directly.
class GmChatBanStore {
public:
    explicit GmChatBanStore(storage::pg::Database& database);

    bool permitted();

    ChatBanMutationResult set_by_character(const std::string& actor_char, const std::string& target,
                                           uint32_t minutes, const std::string& reason);
    ChatBanMutationResult set_by_account(const std::string& actor_account, const std::string& target,
                                         uint32_t minutes, const std::string& reason);
    ChatBanMutationResult clear_by_character(const std::string& actor_char, const std::string& target,
                                             const std::string& reason);
    ChatBanMutationResult clear_by_account(const std::string& actor_account, const std::string& target,
                                           const std::string& reason);
    std::vector<ChatBanEntry> list_active();

private:
    storage::pg::Database& database_;
};

}  // namespace aoc::gm_tools
