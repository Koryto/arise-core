#undef NDEBUG
#include "features/gm_tools/storage/gm_moderation_store.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>

int main() {
    using namespace aoc::storage::pg;
    const auto* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "SKIP: GM moderation needs a throwaway PostgreSQL server (AOC_DATABASE_URL)\n";
        return 0;
    }
    aoc::test::OwnDatabase own(url, "aoc_test_gm_moderation");
    Database database(own.url());
    apply_schema(database);
    const std::string gm(32, 'a'), player(32, 'b'), other_gm(32, 'c'), staff(32, 'd'), alternate(32, 'e');
    {
        auto session = database.session();
        for (int i = 2; i <= 5; ++i)
            session.exec("insert into account.accounts(id,username,password_hash,status,is_support) values ($1::uuid,$2,'not-a-hash','active',$3::boolean)",
                         {"00000000-0000-0000-0000-00000000000" + std::to_string(i), "test_" + std::to_string(i), i == 5 ? "true" : "false"});
        const auto add = [&](const std::string& id, const std::string& account, bool master) {
            session.exec("insert into player.characters(id,name,account_id,game_master) values ($1,$1,$2,$3::boolean)",
                         {id, account, master ? "true" : "false"});
        };
        add(gm, "00000000000000000000000000000002", true);
        add(player, "00000000000000000000000000000003", false);
        add(other_gm, "00000000000000000000000000000004", true);
        add(staff, "00000000000000000000000000000005", false);
        add(alternate, "00000000000000000000000000000002", false);
        add(std::string(32, '9'), "00000000000000000000000000000003", false);
    }
    aoc::gm_tools::GmModerationStore store(database);
    const auto siblings = store.account_characters(player);
    assert((siblings == std::vector<std::string>{std::string(32, '9'), player}));
    assert(store.moderate(player, gm, "banned", 0, "not allowed") == "forbidden");
    assert(store.moderate(gm, gm, "banned", 0, "self") == "protected");
    assert(store.moderate(gm, alternate, "banned", 0, "own account") == "protected");
    assert(store.moderate(gm, other_gm, "banned", 0, "staff") == "protected");
    assert(store.moderate(gm, staff, "banned", 0, "support staff") == "protected");
    assert(store.moderate(gm, std::string(32, 'f'), "banned", 0, "missing") == "none");
    {
        auto session = database.session();
        session.exec("insert into account.sessions(id,account_id,kind,expires_at)"
                     " values ('00000000-0000-0000-0000-000000000099','00000000-0000-0000-0000-000000000003',"
                     " 'launcher',now()+interval '1 day')");
    }
    assert(store.moderate(gm, player, "kick", 0, "warning") == "ok");
    assert(store.moderate(gm, player, "banned", 0, "confirmed abuse") == "ok");
    {
        auto session = database.session();
        const auto row = session.exec("select status,status_reason from account.accounts where username='test_3'");
        assert(row.text(0, 0) == "banned" && row.text(0, 1) == "confirmed abuse");
        assert(session.exec("select revoked_at is not null and revoke_reason='banned' from account.sessions"
                            " where id='00000000-0000-0000-0000-000000000099'").boolean(0, 0));
        assert(session.exec("select count(*) from account.events where kind='banned' and actor=$1", {"gm:" + gm}).integer(0, 0) == 1);
    }
    assert(store.moderate(gm, player, "active", 0, "appeal accepted") == "ok");
    assert(store.moderate(gm, player, "suspended", 60, "review") == "ok");
    {
        auto session = database.session();
        assert(session.exec("select status='suspended' and status_until > now() from account.accounts where username='test_3'").boolean(0, 0));
        session.exec("update account.accounts set status='banned' where username='test_2'");
    }
    assert(store.moderate(gm, player, "active", 0, "inactive GM") == "forbidden");
    std::cout << "GM moderation protections and persistence pass\n";
}
