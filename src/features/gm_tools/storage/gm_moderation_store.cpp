#include "features/gm_tools/storage/gm_moderation_store.h"

namespace aoc::gm_tools {

GmModerationStore::GmModerationStore(storage::pg::Database& database) : database_(database) {}

std::string GmModerationStore::moderate(const std::string& actor, const std::string& target,
                                       const std::string& status, uint32_t minutes, const std::string& reason) {
    auto session = database_.session();
    return session.exec("select account.gm_moderate_character($1, $2, $3, $4::integer, $5)",
                        {actor, target, status, std::to_string(minutes), reason}).text(0, 0);
}

std::string GmModerationStore::moderate_as_account(const std::string& actor_account, const std::string& target,
                                                 const std::string& status, uint32_t minutes, const std::string& reason) {
    auto session = database_.session();
    return session.exec("select account.gm_moderate_as_account($1::uuid, $2, $3, $4::integer, $5)",
                        {actor_account, target, status, std::to_string(minutes), reason}).text(0, 0);
}

std::vector<std::string> GmModerationStore::account_characters(const std::string& target) {
    auto session = database_.session();
    const auto rows = session.exec(
        "select c.id from player.characters target "
        "join player.characters c on c.account_id = target.account_id "
        "where target.id = $1 "
        "  and (c.id = target.id "
        "       or target.account_id not in ('00000000-0000-0000-0000-000000000000'::uuid, "
        "                                    '00000000-0000-0000-0000-000000000001'::uuid)) "
        "order by c.id collate \"C\"",
        {target});
    std::vector<std::string> out;
    out.reserve(rows.rows());
    for (int row = 0; row < rows.rows(); ++row) out.push_back(rows.text(row, 0));
    return out;
}

}  // namespace aoc::gm_tools
