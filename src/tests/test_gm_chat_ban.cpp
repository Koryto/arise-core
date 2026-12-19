#undef NDEBUG
#include "features/gm_tools/data/chat_ban.h"
#include "features/gm_tools/data/permissions.h"
#include "features/gm_tools/storage/gm_chat_ban_store.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

int main() {
    using namespace aoc::gm_tools;

    // 1. Duration parsing
    assert(parse_chatban_duration_minutes("perm") == 0u);
    assert(parse_chatban_duration_minutes("PERMANENT") == 0u);
    assert(parse_chatban_duration_minutes("forever") == 0u);
    assert(parse_chatban_duration_minutes("0") == 0u);
    assert(parse_chatban_duration_minutes("30") == 30u);
    assert(parse_chatban_duration_minutes("15m") == 15u);
    assert(parse_chatban_duration_minutes("2h") == 120u);
    assert(parse_chatban_duration_minutes("7d") == 10080u);
    assert(parse_chatban_duration_minutes("1w") == 10080u);
    assert(parse_chatban_duration_minutes(" 45min ") == 45u);
    assert(!parse_chatban_duration_minutes(""));
    assert(!parse_chatban_duration_minutes("-10"));
    assert(!parse_chatban_duration_minutes("0m"));
    assert(!parse_chatban_duration_minutes("525601"));
    assert(!parse_chatban_duration_minutes("366d"));
    assert(!parse_chatban_duration_minutes("abc"));
    assert(!parse_chatban_duration_minutes("10x"));

    // 2. Formatting & account normalization
    assert(format_chatban_duration_minutes(0) == "permanent");
    assert(format_chatban_duration_minutes(45) == "45m");
    assert(format_chatban_duration_minutes(120) == "2h");
    assert(format_chatban_duration_minutes(1500) == "1d 1h");
    assert(format_chatban_remaining(std::nullopt, 1000) == "permanent");
    assert(format_chatban_remaining(1030, 1000) == "<1m");
    assert(format_chatban_remaining(1000 + 3600, 1000) == "1h");
    assert(normalize_chatban_account("00000000-0000-0000-0000-00000000000A") ==
           "0000000000000000000000000000000a");
    assert(normalize_chatban_account("0000000000000000000000000000000a") ==
           "0000000000000000000000000000000a");
    assert(normalize_chatban_account("not-a-uuid").empty());

    // 3. In-memory registry (expiry, dashed/undashed lookup, clear, list)
    ChatBanRegistry reg;
    ChatBanEntry timed;
    timed.account_id = "00000000-0000-0000-0000-000000000003";
    timed.reason = "Spamming global";
    timed.actor = "gm:Admin";
    timed.created_epoch = 1000;
    timed.until_epoch = 2000;
    reg.set(timed);

    const auto hit = reg.active("00000000000000000000000000000003", 1500);
    assert(hit.has_value());
    assert(hit->reason == "Spamming global");
    assert(format_chatban_notice(*hit, 1500).find("Spamming global") != std::string::npos);
    assert(format_chatban_notice(*hit, 1500).find("remaining:") != std::string::npos);

    // Expired entry is pruned automatically
    assert(!reg.active("00000000-0000-0000-0000-000000000003", 2000).has_value());
    assert(reg.size() == 0);

    ChatBanEntry perm;
    perm.account_id = "00000000-0000-0000-0000-000000000004";
    perm.reason = "Harassment";
    perm.actor = "account:admin";
    perm.created_epoch = 1100;
    reg.set(perm);
    assert(reg.active("00000000-0000-0000-0000-000000000004", 999999999).has_value());
    assert(format_chatban_notice(perm, 1200).find("permanently chat-banned") != std::string::npos);
    assert(reg.clear("00000000000000000000000000000004"));
    assert(!reg.active("00000000-0000-0000-0000-000000000004", 1200).has_value());

    // 4. Command & Dev-API capability parity
    assert(command_capabilities("!chatban Toxic") == (std::vector<std::string>{"investigate.records"}));
    assert(command_capabilities("!chatban Toxic 60m Spam") == (std::vector<std::string>{"moderate.kick"}));
    assert(command_capabilities("!unchatban Toxic") == (std::vector<std::string>{"moderate.kick"}));
    assert(command_capabilities("!chatbans") == (std::vector<std::string>{"investigate.records"}));
    assert(request_capabilities("console", nlohmann::json{{"op", "player.chatban"}}) ==
           (std::vector<std::string>{"moderate.kick"}));
    assert(request_capabilities("console", nlohmann::json{{"op", "player.unchatban"}}) ==
           (std::vector<std::string>{"moderate.kick"}));
    assert(request_capabilities("console", nlohmann::json{{"op", "player.chatbans"}}) ==
           (std::vector<std::string>{"investigate.records"}));

    // 5. Postgres persistence, security definer, staff/self protection, and audit trail
    const auto* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_gm_chat_ban: offline checks pass (set AOC_DATABASE_URL for Postgres tests)\n";
        return 0;
    }

    using namespace aoc::storage::pg;
    aoc::test::OwnDatabase own(url, "aoc_test_gm_chat_ban");
    Database database(own.url());
    apply_schema(database);

    const std::string gm_char(32, 'a'), player_char(32, 'b'), alt_char(32, '9'), other_gm(32, 'c'), staff_char(32, 'd');
    const std::string acct_gm = "00000000-0000-0000-0000-000000000002";
    const std::string acct_player = "00000000-0000-0000-0000-000000000003";
    const std::string acct_other_gm = "00000000-0000-0000-0000-000000000004";
    const std::string acct_staff = "00000000-0000-0000-0000-000000000005";
    {
        auto session = database.session();
        session.exec("insert into account.accounts(id,username,password_hash,status,is_support) values "
                     "($1::uuid,'gm_user','x','active',false),"
                     "($2::uuid,'player_user','x','active',false),"
                     "($3::uuid,'other_gm','x','active',false),"
                     "($4::uuid,'staff_user','x','active',true)",
                     {acct_gm, acct_player, acct_other_gm, acct_staff});
        session.exec("insert into account.gm_permissions(account_id,role,allow,deny,revision) values ($1::uuid,'moderator','{}','{}',1)",
                     {acct_gm});
        const auto add_char = [&](const std::string& cid, const std::string& cname, const std::string& acct, bool is_gm) {
            session.exec("insert into player.characters(id,name,account_id,game_master) values ($1,$2,$3::uuid,$4::boolean)",
                         {cid, cname, acct, is_gm ? "true" : "false"});
        };
        add_char(gm_char, "GmAlice", acct_gm, true);
        add_char(player_char, "ToxicBob", acct_player, false);
        add_char(alt_char, "BobAlt", acct_player, false);
        add_char(other_gm, "GmCharlie", acct_other_gm, true);
        add_char(staff_char, "SupportDave", acct_staff, false);
    }

    GmChatBanStore store(database);
    assert(store.permitted());

    // Protection checks
    assert(store.set_by_character(player_char, "ToxicBob", 30, "not gm").outcome == "forbidden");
    assert(store.set_by_character(gm_char, "GmAlice", 30, "self").outcome == "protected");
    assert(store.set_by_character(gm_char, "GmCharlie", 30, "other gm").outcome == "protected");
    assert(store.set_by_character(gm_char, "SupportDave", 30, "staff").outcome == "protected");
    assert(store.set_by_character(gm_char, "NobodyHere", 30, "missing").outcome == "none");

    // Case-insensitive name lookup + timed ban
    const auto timed_res = store.set_by_account(acct_gm, "toxicbob", 60, "Spam in global");
    assert(timed_res.outcome == "ok");
    assert(normalize_chatban_account(timed_res.account_id) == normalize_chatban_account(acct_player));
    assert(timed_res.character_name == "ToxicBob");
    assert(timed_res.until_epoch.has_value());

    auto active = store.list_active();
    assert(active.size() == 1);
    assert(active[0].reason == "Spam in global");
    assert(active[0].characters.find("ToxicBob") != std::string::npos);
    assert(active[0].characters.find("BobAlt") != std::string::npos);

    // Upsert to permanent by 32-hex character id of alt
    const auto perm_res = store.set_by_character(gm_char, alt_char, 0, "Repeated abuse");
    assert(perm_res.outcome == "ok");
    assert(!perm_res.until_epoch.has_value());
    active = store.list_active();
    assert(active.size() == 1);
    assert(!active[0].until_epoch.has_value());
    assert(active[0].reason == "Repeated abuse");

    // Lift by alt name
    const auto clear_res = store.clear_by_account(acct_gm, "bobalt", "Appeal accepted");
    assert(clear_res.outcome == "ok");
    assert(store.list_active().empty());
    assert(store.clear_by_account(acct_gm, "ToxicBob", "Already lifted").outcome == "not_banned");

    // Audit rows and security definer checks
    {
        auto session = database.session();
        assert(session.exec("select count(*) from account.events where account_id = $1::uuid and kind = 'gm_chatban'",
                            {acct_player}).integer(0, 0) == 2);
        assert(session.exec("select count(*) from account.events where account_id = $1::uuid and kind = 'gm_unchatban'",
                            {acct_player}).integer(0, 0) == 1);
        for (const char* sig : {"account.gm_chatban_set(text,uuid,text,integer,text)",
                                "account.gm_chatban_clear(text,uuid,text,text)",
                                "account.chatban_active_list()"}) {
            const auto row = session.exec(
                "select p.prosecdef, not exists(select 1 from aclexplode(coalesce(p.proacl, acldefault('f', p.proowner))) x"
                " where x.grantee = 0 and x.privilege_type = 'EXECUTE') from pg_proc p where p.oid = $1::regprocedure",
                {sig});
            assert(row.boolean(0, 0) && row.boolean(0, 1));
            const auto& optional = server_optional_account_functions();
            assert(std::find(optional.begin(), optional.end(), sig) != optional.end());
        }
    }

    std::cout << "test_gm_chat_ban: all offline and Postgres tests pass\n";
    return 0;
}
