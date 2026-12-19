// The development account's in-game GM line on a local dev instance (features/gm_tools/data/permissions.h,
// development_account_trusted; docs/gm-tools.md "The development account").
//
// AOC_AUTH=allow binds a lobby stream without a game token to the development account, and the handshake gives its
// connection the ticket account net::kLocalAccount ("local"). No account policy can name "local" (PermissionStore::active
// reads only an account uuid), so with migration 109's account powers alone every chat command of that character
// ("!nodelevel Joeva 3", "!help"), every GM RPC, every mod item grant would be refused and its hidden, fly and god modes
// cleared within five seconds. The rule: on an instance that runs the dev tools with AOC_AUTH=allow, that one
// account passes on the character's GM flag, as every GM did before migration 109; anywhere else, and for every real
// account, the account powers decide.
//
// GameServer cannot be built without a database, so its four gates are pinned by their source, as test_gm_permissions
// pins develop's.
#undef NDEBUG
#include "features/gm_tools/data/permissions.h"
#include "net/connection/entry_tickets.h"

#include <algorithm>
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
using aoc::gm_tools::development_account_trusted;

std::string source(const char* relative) {
    std::ifstream file(std::string(AOC_REPO_ROOT) + "/" + relative);
    assert(file);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// The text from `from` to `to` (exclusive), both of which must be in `text`, in that order.
std::string between(const std::string& text, const std::string& from, const std::string& to) {
    const auto begin = text.find(from);
    assert(begin != std::string::npos);
    const auto end = text.find(to, begin + from.size());
    assert(end != std::string::npos);
    return text.substr(begin, end - begin);
}
}  // namespace

int main() {
    // ── The rule ──────────────────────────────────────────────────────────────────────────────────────────────────
    const std::string local(aoc::net::kLocalAccount);
    assert(local == "local");
    assert(development_account_trusted(local, true, "allow"));               // a local dev instance: the GM flag decides
    assert(!development_account_trusted(local, false, "allow"));             // AOC_DEV_TOOLS=0 (or a live build): powers
    assert(!development_account_trusted(local, true, "require"));            // AOC_AUTH=require: powers
    assert(!development_account_trusted(local, false, "require"));
    assert(!development_account_trusted("00000000000000000000000000000001", true, "allow"));  // a uuid is a real account
    assert(!development_account_trusted("0123456789abcdef0123456789abcdef", true, "allow"));
    assert(!development_account_trusted("", true, "allow"));                 // a connection with no ticket account
    assert(!development_account_trusted("LOCAL", true, "allow"));            // exact, as the handshake writes it
    assert(!development_account_trusted("local ", true, "allow"));
    assert(!development_account_trusted(local, true, "Allow"));              // dev_settings lowercases a Choice itself
    assert(!development_account_trusted(local, true, ""));

    // The command the round 7 test plan starts with needs world.edit, a power "local" can never hold: without the
    // rule the chat line is refused, with it run_gm_line marks the line trusted before the gate (pinned below).
    const auto nodelevel = aoc::gm_tools::command_capabilities("!nodelevel Joeva 3");
    assert(nodelevel.size() == 1 && nodelevel.front() == "world.edit");
    // Round 7's and the crafting commands each need a power now (features/gm_tools/data/command_catalog.cpp), which
    // "local" can never hold either; a name no command carries still needs every power.
    for (const auto* line : {"!mayorcom", "!giverecipe 1", "!jobs", "!finishjobs"})
        assert(!aoc::gm_tools::command_capabilities(line).empty());
    assert(aoc::gm_tools::command_capabilities("!spawnpoints").size() == aoc::gm_tools::capabilities().size());

    // ── GameServer: read once, from the dev tools switch and AOC_AUTH ──────────────────────────────────────────────
    const auto header = source("src/net/game_server/game_server.h");
    assert(header.find("bool gm_dev_tools_on_ = AOC_DEV_TOOLS && aoc::config::dev_settings::flag(\"AOC_DEV_TOOLS\");") !=
           std::string::npos);
    assert(header.find("std::string gm_auth_mode_ = aoc::config::dev_settings::choice(\"AOC_AUTH\");") != std::string::npos);
    assert(header.find("return aoc::gm_tools::development_account_trusted(cs.account, gm_dev_tools_on_, gm_auth_mode_);") !=
           std::string::npos);

    // ── The chat line: after both refusals (no session, no GM flag), before the per-part account gate ──────────────
    const auto console = source("src/net/game_server/game_server_console.cpp");
    const auto line = between(console, "std::vector<aoc::net::ConsoleReply> GameServer::run_gm_line(", "aoc::net::run_command_line(part,");
    const auto no_gm = line.find("if (!state->identity.game_master) {");
    const auto trust = line.find("if (development_account_gm(cs)) trusted_console = true;");
    const auto parts = line.find("for (const auto& part : aoc::net::split_command_line(line)) {");
    const auto gate = line.find("if (!trusted_console && known && !gm_permissions_.command_allowed(cs.account, part)) {");
    assert(no_gm != std::string::npos && trust != std::string::npos && parts != std::string::npos && gate != std::string::npos);
    assert(no_gm < trust && trust < parts && parts < gate);
    // trusted_console means nothing else in run_gm_line, so the rule widens only the account gate.
    size_t uses = 0;
    for (auto at = line.find("trusted_console"); at != std::string::npos; at = line.find("trusted_console", at + 1)) ++uses;
    assert(uses == 3);  // the parameter, the rule, the gate

    // ── The GM RPCs: after the GM flag refusal, before the permission answer ───────────────────────────────────────
    const auto rpc = between(console, "void GameServer::handle_gm_rpc(", "const auto& id = state->identity.id;");
    assert(rpc.find("if (!state || !state->identity.game_master) {") <
           rpc.find("if (!development_account_gm(cs) && !gm_permissions_.rpc_allowed(cs.account, field)) {"));
    assert(rpc.find("if (!development_account_gm(cs) && !gm_permissions_.rpc_allowed(cs.account, field)) {") != std::string::npos);

    // ── The mod's item grant (gm:give): the GM flag is gm_items::handle's own check ───────────────────────────────
    const auto guild = source("src/net/game_server/guild.inl");
    assert(guild.find("if (!development_account_gm(*cs) && !gm_permissions_.allows(cs->account, \"items.give\"))") !=
           std::string::npos);
    assert(guild.find("if (!cs || !state) throw std::runtime_error(\"no session\");") <
           guild.find("if (!development_account_gm(*cs) && !gm_permissions_.allows(cs->account, \"items.give\"))"));

    // ── The five-second mode recheck: the development account's modes are left as they are ────────────────────────
    const auto server = source("src/net/game_server/game_server.cpp");
    const auto heartbeat = between(server, "step(\"gm_permissions\", [&] {", "step(\"settle_player_death\"");
    const auto keeps = heartbeat.find("if (development_account_gm(cs)) return;");
    const auto retains = heartbeat.find("gm_permissions_.retain_modes(cs.account, true,");
    assert(keeps != std::string::npos && retains != std::string::npos && keeps < retains);
    // And the start log names the rule when it is on.
    assert(server.find("if (aoc::gm_tools::development_account_trusted(aoc::net::kLocalAccount, gm_dev_tools_on_, gm_auth_mode_))") !=
           std::string::npos);

    // ── The ticket account really is "local" for the development account (what the rule compares with) ────────────
    const auto xclient = source("src/services/xclient/xclient_service.h");
    assert(xclient.find("return account_id == aoc::accounts::kDevAccountId ? std::string(aoc::net::kLocalAccount) : account_id;") !=
           std::string::npos);
    const auto handshake = source("src/net/connection/handshake_service.h");
    assert(handshake.find("cs.account = std::move(ticket_account);") != std::string::npos);

    std::cout << "GM development account: trusted only on a dev instance with AOC_AUTH=allow; four gates pinned\n";
}
