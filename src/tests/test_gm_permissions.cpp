#undef NDEBUG
#include "features/gm_tools/data/permissions.h"
#include "net/rpc/net_function_table.h"

#include <algorithm>
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

namespace {
using namespace aoc::gm_tools;
using Json = nlohmann::json;
bool has(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}
void expect(const std::vector<std::string>& actual, std::initializer_list<const char*> expected) {
    std::set<std::string> want;
    for (const auto* value : expected) want.insert(value);
    const std::set<std::string> got(actual.begin(), actual.end());
    if (got != want) {
        std::cerr << "expected {";
        for (const auto& v : want) std::cerr << " " << v;
        std::cerr << " } got {";
        for (const auto& v : got) std::cerr << " " << v;
        std::cerr << " }\n";
    }
    assert(got == want);
}
std::string source(const char* relative) {
    std::ifstream file(std::string(AOC_REPO_ROOT) + "/" + relative);
    assert(file);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
}

int main() {
    assert(capabilities().size() == capabilities().size());
    PermissionPolicy policy;
    assert(effective_capabilities(policy).empty());
    policy.role = "investigator";
    expect(effective_capabilities(policy), {"investigate.logs", "investigate.records", "chat.read"});
    policy.role = "moderator";
    assert(!has(effective_capabilities(policy), "investigate.sessions"));
    assert(has(effective_capabilities(policy), "moderate.ban"));
    assert(!has(effective_capabilities(policy), "items.give"));
    assert(has(effective_capabilities(policy), "chat.read"));
    assert(has(effective_capabilities(policy), "chat.send"));
    assert(!has(effective_capabilities(policy), "chat.read_private"));
    policy.role = "gm";
    assert(!has(effective_capabilities(policy), "investigate.sessions"));
    assert(has(effective_capabilities(policy), "items.remove"));
    assert(!has(effective_capabilities(policy), "commands.raw"));
    assert(!has(effective_capabilities(policy), "access.manage"));
    assert(has(effective_capabilities(policy), "chat.read"));
    assert(has(effective_capabilities(policy), "chat.send"));
    assert(!has(effective_capabilities(policy), "chat.read_private"));
    policy.role = "developer";
    assert(has(effective_capabilities(policy), "investigate.sessions"));
    assert(effective_capabilities(policy).size() == capabilities().size() - 1);
    assert(has(effective_capabilities(policy), "chat.read_private"));
    policy.role = "admin";
    assert(has(effective_capabilities(policy), "investigate.sessions"));
    assert(effective_capabilities(policy).size() == capabilities().size());
    assert(has(effective_capabilities(policy), "chat.read_private"));
    policy.allow = {"player.vitals", "unregistered.power"};
    policy.deny = {"player.vitals", "access.manage"};
    assert(!has(effective_capabilities(policy), "player.vitals"));
    assert(!has(effective_capabilities(policy), "access.manage"));
    assert(!has(effective_capabilities(policy), "unregistered.power"));
    policy.deny = {"movement.fly", "movement.hidden", "player.god"};
    const GmModes enabled{true, true, true, false, true};
    assert(!GmModes{}.unnoticed); // a character starts noticed
    const auto revoked = retain_authorized_modes(true, enabled, policy);
    assert(!revoked.hidden && !revoked.fly && !revoked.god && revoked.chased && !revoked.unnoticed);
    policy.deny = {"movement.fly"};
    const auto partial = retain_authorized_modes(true, enabled, policy);
    assert(partial.hidden && !partial.fly && partial.god && !partial.chased && partial.unnoticed);
    const auto unavailable = retain_authorized_modes(true, enabled, std::nullopt);
    assert(!unavailable.hidden && !unavailable.fly && !unavailable.god && unavailable.chased && !unavailable.unnoticed);
    const auto qa_player = retain_authorized_modes(false, enabled, std::nullopt);
    assert(qa_player.hidden && qa_player.fly && qa_player.god && !qa_player.chased && qa_player.unnoticed);
    policy.role = "future-role";
    assert(effective_capabilities(policy).empty());

    PermissionPolicy session_policy;
    session_policy.allow = {"investigate.sessions"};
    expect(effective_capabilities(session_policy), {"investigate.sessions"});
    session_policy.allow.push_back("investigate.records");
    session_policy.deny = {"investigate.sessions"};
    expect(effective_capabilities(session_policy), {"investigate.records"});
    session_policy.deny = {"investigate.records"};
    expect(effective_capabilities(session_policy), {"investigate.sessions"});

    PermissionPolicy chat_policy;
    chat_policy.allow = {"chat.read"};
    expect(effective_capabilities(chat_policy), {"chat.read"});
    chat_policy.allow = {"chat.send"};
    expect(effective_capabilities(chat_policy), {"chat.send"});
    chat_policy.allow = {"chat.read", "chat.send"};
    chat_policy.deny = {"chat.read"};
    expect(effective_capabilities(chat_policy), {"chat.send"});
    chat_policy.deny = {"chat.send"};
    expect(effective_capabilities(chat_policy), {"chat.read"});
    chat_policy.allow = {"chat.read_private"};
    chat_policy.deny.clear();
    expect(effective_capabilities(chat_policy), {"chat.read_private"});
    chat_policy.allow.push_back("chat.read");
    chat_policy.deny = {"chat.read_private"};
    expect(effective_capabilities(chat_policy), {"chat.read"});
    chat_policy.deny = {"chat.read"};
    expect(effective_capabilities(chat_policy), {"chat.read_private"});

    expect(command_capabilities("!giveitem 1; revive; hide on"), {"items.give", "player.vitals", "movement.hidden"});
    expect(command_capabilities("!announce \"a; message\""), {"moderate.announce"});
    expect(command_capabilities("!clearinv mounts"), {"items.remove"});
    expect(command_capabilities("!gold -1"), {"items.remove"});
    expect(command_capabilities("!givegold \"Some Player\" -1"), {"items.remove"});
    expect(command_capabilities("!gold copper 1"), {"items.give", "items.remove"});
    expect(command_capabilities("!givegold \"Some Player\" 1"), {"items.give"});
    // These live node commands change node roles/treasury/reputation, never a player's wallet or inventory.
    // A narrow owner grant works without raw commands or permission-management power; deny still wins.
    const auto command_allowed = [](const PermissionPolicy& account, const std::string& line) {
        const auto effective = effective_capabilities(account);
        const auto required = request_capabilities("console", {{"line", line}});
        return std::all_of(required.begin(), required.end(), [&](const auto& cap) { return has(effective, cap); });
    };
    PermissionPolicy node_editor;
    node_editor.allow = {"world.edit"};
    node_editor.deny = {"items.give", "items.remove"};
    for (const auto* line : {"!setmayor Ann Joeva", "!setmayor \"Ann Lee\" Winstead", "!setmayor \"Ann Lee\" off",
                            "!nodegold Joeva 50", "!nodegold \"New Aela\" -5", "!NODEGOLD Joeva -1",
                            "!noderep Kal Torhum 30000", "!nodesiege Winstead", "!NODESIEGE",
                            "!nodewar declare Winstead vs Halcyon"}) {
        expect(command_capabilities(line), {"world.edit"});
        assert(command_allowed(node_editor, line));
        PermissionPolicy viewer;
        assert(!command_allowed(viewer, line));
        for (const auto* role : {"gm", "developer", "admin"}) {
            PermissionPolicy staff;
            staff.role = role;
            assert(command_allowed(staff, line));
            staff.allow = {"world.edit"};
            staff.deny = {"world.edit"};
            assert(!command_allowed(staff, line));
        }
        node_editor.deny.push_back("world.edit");
        assert(!command_allowed(node_editor, line));
        node_editor.deny.pop_back();
    }
    assert(!command_allowed(node_editor, "!setmayor Ann Joeva; giveitem 1"));
    assert(!command_allowed(node_editor, "!nodegold Joeva -5; givegold Ann 1"));
    for (const auto* line : {"!noderep", "!noderep Kal Torhum", "!nodewar", "!nodewar list"})
        expect(command_capabilities(line), {"investigate.records"});
    // !nodeinv changes the mayor node's stockpile and copper: world.edit, where it needed every power while unmapped.
    expect(command_capabilities("!nodeinv fund"), {"world.edit"});
    expect(command_capabilities("!nodeinv copper 1"), {"world.edit"});
    expect(command_capabilities("!nodeinv"), {"investigate.records"});
    // !dev is gated on commands.dev (developer & admin roles, never plain gm or moderator).
    expect(command_capabilities("!dev on"), {"commands.dev"});
    for (const auto* role : {"viewer", "investigator", "moderator", "gm"}) {
        PermissionPolicy staff;
        staff.role = role;
        assert(!command_allowed(staff, "!dev on"));
    }
    for (const auto* role : {"developer", "admin"}) {
        PermissionPolicy staff;
        staff.role = role;
        assert(command_allowed(staff, "!dev on"));
    }
    assert(command_capabilities("!bot login Cleric 50").size() == capabilities().size() - 1);
    expect(command_capabilities("!bot list"), {"commands.dev", "investigate.records"});
    // !nodegen reads the generation and a node's gifts as a record; its `pay` adds to a stockpile, a node change.
    for (const auto* line : {"!nodegen", "!nodegen Kal Torhum", "!nodegen all", "!NODEGEN Joeva"})
        expect(command_capabilities(line), {"investigate.records"});
    for (const auto* line : {"!nodegen pay", "!nodegen Kal Torhum pay", "!nodegen all PAY"}) {
        expect(command_capabilities(line), {"world.edit"});
        assert(command_allowed(node_editor, line));
        PermissionPolicy viewer;
        assert(!command_allowed(viewer, line));
    }
    // !nodevassals only reads the vassal tree; !nodesiege (above) frees vassals and is world.edit.
    expect(command_capabilities("!nodevassals"), {"investigate.records"});
    expect(command_capabilities("!nodevassals Winstead"), {"investigate.records"});
    expect(command_capabilities("!res info 1"), {"commands.dev", "investigate.records"});
    // !worldevent, a power per verb (DESIGN.md 2.6 of the world-events study); !event, the old population events, keeps world.spawn.
    for (const auto* line : {"!worldevent", "!worldevent list", "!worldevent list goblin", "!WORLDEVENT INFO goblin",
                            "!worldevent status", "!worldevent status goblin"})
        expect(command_capabilities(line), {"investigate.records"});
    for (const auto* line : {"!worldevent start goblin", "!worldevent start goblin here force", "!worldevent stop goblin",
                            "!worldevent stop goblin complete", "!worldevent skip goblin", "!worldevent stage goblin 2",
                            "!worldevent ff goblin 600", "!worldevent despawn target", "!worldevent despawn all goblin"})
        expect(command_capabilities(line), {"world.spawn"});
    expect(command_capabilities("!worldevent goto goblin"), {"movement.teleport"});
    // The schedule (M2): showing it is a record, its mode and pauses change the world.
    for (const auto* line : {"!worldevent schedule", "!worldevent schedule goblin", "!worldevent schedule Grumpy Grem"})
        expect(command_capabilities(line), {"investigate.records"});
    for (const auto* line : {"!worldevent schedule retail", "!worldevent schedule MANUAL", "!worldevent schedule off",
                            "!worldevent schedule on", "!worldevent pause", "!worldevent pause goblin",
                            "!worldevent unpause", "!worldevent unpause goblin"})
        expect(command_capabilities(line), {"world.edit"});
    assert(command_capabilities("!worldevent future").size() == capabilities().size());
    // !worldvar: reading is a record, a set changes the world.
    for (const auto* line : {"!worldvar", "!worldvar list", "!worldvar get HarbingerLockout"})
        expect(command_capabilities(line), {"investigate.records"});
    expect(command_capabilities("!worldvar set Event_Firebrand_Lockout 1"), {"world.edit"});
    assert(command_capabilities("!worldvar clear").size() == capabilities().size());
    expect(command_capabilities("!event list"), {"investigate.records"});
    expect(command_capabilities("!event Riverlands"), {"world.spawn"});
    {
        PermissionPolicy investigator;
        investigator.role = "investigator";
        assert(command_allowed(investigator, "!worldevent status goblin") == has(effective_capabilities(investigator), "investigate.records"));
        PermissionPolicy spawner;
        spawner.allow = {"world.spawn"};
        assert(command_allowed(spawner, "!worldevent start goblin") && !command_allowed(spawner, "!worldevent goto goblin"));
        assert(!command_allowed(spawner, "!worldevent info goblin"));
    }
    expect(command_capabilities("!res near"), {"commands.dev", "investigate.records"});
    // !stat, !kill, !heal and the rest of the old map's names are no command: every power, as any unknown name.
    for (const auto* line : {"!stat health 0", "!kill me", "!heal", "!summon Ann", "!loadout a"})
        assert(command_capabilities(line).size() == capabilities().size());
    for (const auto* line : {"!cast Fireball", "!arena", "!face nearest", "!nudge", "!walk", "!hit 1", "!hitme 1"}) {
        const auto required = command_capabilities(line);
        assert(required.size() == capabilities().size() - 1 && !has(required, "access.manage"));
        PermissionPolicy developer;
        developer.role = "developer";
        const auto effective = effective_capabilities(developer);
        for (const auto& cap : required) assert(has(effective, cap));
    }
    expect(command_capabilities("!setspeed 2"), {"player.edit"});
    // Making a character a game master hands out the GM flag: the power that manages access.
    expect(command_capabilities("!setgm Ann on"), {"access.manage"});
    assert(command_capabilities("!futuregrant on").size() == capabilities().size());
    assert(command_capabilities("!giveitem 1; futuregrant").size() == capabilities().size());

    expect(request_capabilities("character", {{"operation", "set_gm_hidden"}}), {"movement.hidden"});
    expect(request_capabilities("character", {{"operation", "set_gm_no_clip"}}), {"movement.fly"});
    expect(request_capabilities("character", {{"operation", "set_health"}}), {"player.vitals"});
    assert(request_capabilities("character", {{"operation", "set_game_master"}}).size() == capabilities().size());
    expect(request_capabilities("inventory", {{"operation", "remove_item"}}), {"items.remove"});
    assert(request_capabilities("inventory", {{"operation", "replace_inventory"}}).size() == capabilities().size());
    expect(request_capabilities("console", {{"op", "player.moderate"}, {"status", "banned"}}), {"moderate.ban"});
    expect(request_capabilities("console", {{"op", "gm.permissions.set"}}), {"access.manage"});
    expect(request_capabilities("console", {{"op", "server.logs"}}), {"investigate.logs"});
    expect(request_capabilities("console", {{"op", "player.teleport"}}), {"movement.teleport"});
    expect(request_capabilities("console", {{"op", "player.teleport"}, {"navmesh_proof", Json::object()}}), {"movement.teleport", "investigate.records"});
    for (const auto* op : {"gm.records.characters", "gm.records.account_characters", "gm.records.character", "gm.records.inventory", "gm.records.ledger",
                           "gm.records.discrepancies", "gm.records.sessions", "gm.records.audit"})
        expect(request_capabilities("console", {{"op", op}}), {"investigate.records"});
    assert(request_capabilities("console", {{"op", "gm.records.future"}}).size() == capabilities().size());
    expect(request_capabilities("console", {{"op", "gm.records.rename"}}), {"player.edit"});
    expect(request_capabilities("console", {{"op", "anticheat.cases"}}), {"investigate.records"});
    expect(request_capabilities("console", {{"op", "anticheat.case"}}), {"investigate.records"});
    expect(request_capabilities("console", {{"op", "anticheat.review"}}), {"moderate.ban"});
    expect(request_capabilities("console", {{"op", "gm.records.experience"}}), {"player.level"});
    expect(request_capabilities("console", {{"op", "gm.records.remove_item"}}), {"items.remove"});
    for (const auto* op : {"creature.spawn", "res.spawn"}) {
        expect(request_capabilities("console", {{"op", op}}), {"world.spawn"});
        expect(request_capabilities("console", {{"op", op}, {"navmesh_proof", Json::object()}}), {"world.spawn", "investigate.records"});
    }
    for (const auto* op : {"world.snapshot", "world.catalog", "world.navmesh", "world.navmesh_floor", "testing.catalog", "testing.state", "testing.inventory", "items.catalog", "items.get"})
        expect(request_capabilities("console", {{"op", op}}), {"investigate.records"});
    for (const auto* op : {"testing.grant", "testing.skill", "testing.clear_bar"})
        expect(request_capabilities("console", {{"op", op}}), {"player.edit"});
    for (const auto* op : {"testing.cast", "bot.control"})
        assert(request_capabilities("console", {{"op", op}}).size() == capabilities().size() - 1);
    expect(request_capabilities("console", {{"op", "chat.list"}}), {"chat.read"});
    expect(request_capabilities("console", {{"op", "chat.send"}}), {"chat.send"});
    for (const auto* op : {"chat.filter.get", "chat.filter.test", "chat.filter.set"})
        expect(request_capabilities("console", {{"op", op}}), {"access.manage"});
    const Json filter{{"op", "chat.filter.set"}, {"enabled", true}, {"rules", {{{"enabled", true}, {"action", "ban"}}}}};
    expect(request_capabilities("console", filter), {"access.manage", "moderate.ban"});
    auto disabled_filter = filter;
    disabled_filter["enabled"] = false;
    expect(request_capabilities("console", disabled_filter), {"access.manage"});
    assert(request_capabilities("console", {{"op", "creature.future_grant"}}).size() == capabilities().size());
    assert(request_capabilities("console", {{"op", "bot.login"}}).size() == capabilities().size() - 1);
    assert(request_capabilities("console", Json::array()).size() == capabilities().size());
    using Table = aoc::net::rpc::NetFunctionTable;
    for (const auto* name : {"ServerNoClip", "ServerSetCanFly", "ServerSetSpeed"}) {
        const auto index = Table::index_of(name, Table::Cache::Controller);
        assert(index);
        expect(rpc_capabilities(*index), {"movement.fly"});
    }
    const auto give = Table::index_of("ServerGiveItemToPlayer", Table::Cache::Controller);
    assert(give);
    expect(rpc_capabilities(*give), {"items.give"});
    assert(rpc_capabilities(0xffffffff).size() == capabilities().size());

    // Each client-controlled entry point binds authority to the ticket's account before reaching a mutation.
    const auto console = source("src/net/game_server/game_server_console.cpp");
    assert(console.find("!trusted_console && known && !gm_permissions_.command_allowed(cs.account, part)") != std::string::npos);
    assert(console.find("gm_permissions_.rpc_allowed(cs.account, field)") < console.find("line = give_item_to_player"));
    const auto guild = source("src/net/game_server/guild.inl");
    assert(guild.find("gm_permissions_.allows(cs->account, \"items.give\")") != std::string::npos);
    const auto server = source("src/net/game_server/game_server.cpp");
    assert(server.find("cs.gm_permissions_due = now + aoc::gm_tools::kModeRecheckInterval") != std::string::npos);
    assert(server.find("gm_permissions_.retain_modes(cs.account, true,") != std::string::npos);
    expect(command_capabilities("!nodexp Winstead 10"), {"commands.dev", "world.edit"});
    expect(command_capabilities("!nodexp Winstead"), {"commands.dev", "investigate.records"});
    expect(command_capabilities("!mail send Ann 5"), {"commands.dev", "items.give"});
    expect(command_capabilities("!mail Ann"), {"investigate.records"});
    expect(command_base_capabilities("!guild"), {"commands.dev", "world.edit"});
    expect(command_base_capabilities("!help"), {});
    assert(command_base_capabilities("!nosuch").size() == capabilities().size());
    {
        PermissionPolicy moderator;
        moderator.role = "moderator";
        const auto effective = effective_capabilities(moderator);
        assert(!has(effective, "commands.dev"));
        assert(holds_all(effective, command_base_capabilities("!announce")));
        assert(holds_all(effective, command_base_capabilities("!goto")));
        assert(holds_all(effective, command_base_capabilities("!nodeinfo")));
        assert(!holds_all(effective, command_base_capabilities("!giveitem")));
        assert(!holds_all(effective, command_base_capabilities("!nodexp")));
        assert(!holds_all(effective, command_base_capabilities("!setlevel")));
        PermissionPolicy developer;
        developer.role = "developer";
        assert(has(effective_capabilities(developer), "commands.dev"));
        assert(holds_all(effective_capabilities(developer), command_base_capabilities("!reset")));
        PermissionPolicy gm;
        gm.role = "gm";
        assert(!holds_all(effective_capabilities(gm), command_base_capabilities("!reset")));
        assert(holds_all(effective_capabilities(gm), command_base_capabilities("!giveitem")));
    }
    expect(request_capabilities("console", {{"op", "commands.list"}}), {});
    expect(request_capabilities("console", {{"op", "tuning.get"}}), {});
    expect(request_capabilities("console", {{"op", "tuning.set"}}), {"server.control"});

    // Keep the latest SQL capability registries in schema.h identical to C++ capabilities().
    {
        const auto schema = source("src/storage/postgres/schema.h");
        const auto sql_array = [&](const char* fn_marker, const char* arr_marker) {
            const auto fn_pos = schema.rfind(fn_marker);
            assert(fn_pos != std::string::npos);
            const auto arr_pos = schema.find(arr_marker, fn_pos);
            assert(arr_pos != std::string::npos);
            const auto start_pos = arr_pos + std::string_view(arr_marker).size();
            const auto end_pos = schema.find(']', start_pos);
            assert(end_pos != std::string::npos);
            std::set<std::string> ids;
            for (size_t i = start_pos; i < end_pos; ++i) {
                if (schema[i] != '\'') continue;
                const auto close = schema.find('\'', i + 1);
                assert(close != std::string::npos && close < end_pos);
                ids.insert(schema.substr(i + 1, close - i - 1));
                i = close;
            }
            return ids;
        };
        std::set<std::string> cpp_caps;
        for (const auto& cap : capabilities()) cpp_caps.insert(cap.id);
        assert(sql_array("function account.gm_effective_capabilities(", "unnest(array[") == cpp_caps);
        assert(sql_array("function account.gm_permissions_save(", "v_caps constant text[] := array[") == cpp_caps);
    }
    std::cout << "GM permissions: role defaults, denials, alternate routes and game gates pass\n";
}
