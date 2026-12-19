#include "features/gm_tools/storage/gm_chat_ban_store.h"

#include <cstdlib>

namespace aoc::gm_tools {
namespace {

ChatBanMutationResult read_set_row(const storage::pg::Result& rows) {
    ChatBanMutationResult out;
    if (rows.rows() <= 0) {
        out.outcome = "none";
        return out;
    }
    out.outcome = rows.text(0, 0);
    if (!rows.null(0, 1)) out.account_id = rows.text(0, 1);
    if (!rows.null(0, 2)) out.character_name = rows.text(0, 2);
    if (!rows.null(0, 3)) out.until_epoch = rows.integer(0, 3);
    if (!rows.null(0, 4)) out.reason = rows.text(0, 4);
    return out;
}

ChatBanMutationResult read_clear_row(const storage::pg::Result& rows) {
    ChatBanMutationResult out;
    if (rows.rows() <= 0) {
        out.outcome = "none";
        return out;
    }
    out.outcome = rows.text(0, 0);
    if (!rows.null(0, 1)) out.account_id = rows.text(0, 1);
    if (!rows.null(0, 2)) out.character_name = rows.text(0, 2);
    return out;
}

}  // namespace

GmChatBanStore::GmChatBanStore(storage::pg::Database& database) : database_(database) {}

bool GmChatBanStore::permitted() {
    auto session = database_.session();
    for (const char* sig : {"account.gm_chatban_set(text,uuid,text,integer,text)",
                            "account.gm_chatban_clear(text,uuid,text,text)",
                            "account.chatban_active_list()"}) {
        if (!session.exec("select coalesce(has_function_privilege(current_user, to_regprocedure($1), 'EXECUTE'), false)",
                          {sig}).boolean(0, 0))
            return false;
    }
    return true;
}

ChatBanMutationResult GmChatBanStore::set_by_character(const std::string& actor_char, const std::string& target,
                                                       uint32_t minutes, const std::string& reason) {
    auto session = database_.session();
    return read_set_row(session.exec(
        "select out_outcome, out_account_id::text, out_character_name, out_until_epoch, out_reason "
        "from account.gm_chatban_set($1, null::uuid, $2, $3::integer, $4)",
        {actor_char, target, std::to_string(minutes), reason}));
}

ChatBanMutationResult GmChatBanStore::set_by_account(const std::string& actor_account, const std::string& target,
                                                     uint32_t minutes, const std::string& reason) {
    auto session = database_.session();
    return read_set_row(session.exec(
        "select out_outcome, out_account_id::text, out_character_name, out_until_epoch, out_reason "
        "from account.gm_chatban_set(null::text, $1::uuid, $2, $3::integer, $4)",
        {actor_account, target, std::to_string(minutes), reason}));
}

ChatBanMutationResult GmChatBanStore::clear_by_character(const std::string& actor_char, const std::string& target,
                                                         const std::string& reason) {
    auto session = database_.session();
    return read_clear_row(session.exec(
        "select out_outcome, out_account_id::text, out_character_name "
        "from account.gm_chatban_clear($1, null::uuid, $2, $3)",
        {actor_char, target, reason}));
}

ChatBanMutationResult GmChatBanStore::clear_by_account(const std::string& actor_account, const std::string& target,
                                                       const std::string& reason) {
    auto session = database_.session();
    return read_clear_row(session.exec(
        "select out_outcome, out_account_id::text, out_character_name "
        "from account.gm_chatban_clear(null::text, $1::uuid, $2, $3)",
        {actor_account, target, reason}));
}

std::vector<ChatBanEntry> GmChatBanStore::list_active() {
    auto session = database_.session();
    const auto rows = session.exec(
        "select out_account_id::text, out_username, out_characters, out_reason, out_actor, out_created_epoch, out_until_epoch "
        "from account.chatban_active_list()");
    std::vector<ChatBanEntry> out;
    out.reserve(rows.rows());
    for (int i = 0; i < rows.rows(); ++i) {
        ChatBanEntry e;
        e.account_id = rows.text(i, 0);
        e.username = rows.text(i, 1);
        e.characters = rows.text(i, 2);
        e.reason = rows.text(i, 3);
        e.actor = rows.text(i, 4);
        e.created_epoch = rows.integer(i, 5);
        if (!rows.null(i, 6)) e.until_epoch = rows.integer(i, 6);
        out.push_back(std::move(e));
    }
    return out;
}

}  // namespace aoc::gm_tools
