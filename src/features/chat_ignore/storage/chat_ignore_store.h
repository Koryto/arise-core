#pragma once
// The owner's character-loaded names, persisted independently of account or target GUIDs.
// The retail load path copies FCharacterData.IgnoredCharacters into OwnerInfo.IgnoredCharacterNames;
// docs/chat-ignore.md records that path and the server's separate resource budget.
#include "storage/postgres/connection.h"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class ChatIgnoreLimitReached final : public std::runtime_error {
public:
    ChatIgnoreLimitReached();
};

class ChatIgnoreStore {
public:
    // Server resource budget, not a retail limit. Bound the stored list and every replicated replacement.
    static constexpr size_t kMaxNames = 256;

    explicit ChatIgnoreStore(Database& database);

    std::vector<std::string> load(const std::string& character_id);

    // The caller validates the nonempty UTF-8 name. ASCII case is folded; non-ASCII bytes and the first spelling stay.
    // Serialize changes on the owning character, then return the authoritative list only after COMMIT succeeds.
    // An absent owner throws DatabaseError; an add at the budget throws ChatIgnoreLimitReached. Neither changes rows.
    std::vector<std::string> set_ignored(const std::string& character_id, const std::string& name, bool ignored);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
