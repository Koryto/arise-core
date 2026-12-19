#include "features/gm_tools/data/permissions.h"

#include "features/gm_tools/data/command_catalog.h"

#include "net/chat_commands.h"
#include "net/connection/entry_tickets.h"
#include "net/console/command_line.h"
#include "net/rpc/net_function_table.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace aoc::gm_tools {
namespace {

std::string lower(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

bool known_capability(std::string_view value) {
    const auto& all = capabilities();
    return std::any_of(all.begin(), all.end(), [&](const auto& cap) { return cap.id == value; });
}

std::vector<std::string> all_powers(bool manage = true) {
    std::vector<std::string> out;
    for (const auto& cap : capabilities()) if (manage || cap.id != "access.manage") out.push_back(cap.id);
    return out;
}

std::vector<std::string> expanded(std::string_view capability) {
    if (capability == "testing.run") return all_powers(false);
    if (capability == "commands.raw") return all_powers();
    return {std::string(capability)};
}

nlohmann::json policy_json(const PermissionPolicy& policy) {
    return {{"role", policy.role}, {"allow", policy.allow}, {"deny", policy.deny}, {"revision", policy.revision},
            {"effective", effective_capabilities(policy)}};
}

// The powers one `!` command line needs: its catalog entry's rule for the words given, else its capability, plus
// commands.dev for a development command (features/gm_tools/data/command_catalog.h). A name the catalog does not know
// needs every power.
std::vector<std::string> one_command(const std::string& part) {
    const auto words = net::ChatCommandTable::split(part);
    if (words.empty()) return all_powers();
    const auto* command = find_command(words.front());
    if (!command) return all_powers();
    std::set<std::string> out;
    const auto needed = command->rule ? command->rule(words) : std::vector<std::string>{command->capability};
    for (const auto& cap : needed)
        if (!cap.empty()) for (const auto& power : expanded(cap)) out.insert(power);
    if (command->dev) out.insert("commands.dev");
    return {out.begin(), out.end()};
}

}  // namespace

const std::vector<Capability>& capabilities() {
    static const std::vector<Capability> all{
        {"investigate.logs", "Read and search server logs"}, {"investigate.records", "Read character, inventory and audit records"},
        {"investigate.sessions", "Read sensitive session details (also requires investigate.records)"},
        {"chat.read", "Read public chat and your private conversations"},
        {"chat.read_private", "Investigate all private chat (also requires chat.read)"}, {"chat.send", "Send GM chat messages"},
        // Retained for migration 144 SQL parity (account.gm_effective_capabilities) while Arise Staff is removed.
        {"chat.staff", "Deprecated: retained for migration 144 SQL parity"},
        {"items.give", "Give items"}, {"items.remove", "Remove items"}, {"player.level", "Change levels and XP"},
        {"player.vitals", "Heal, damage and revive players"}, {"player.edit", "Edit names, skills and character state"},
        {"player.god", "Toggle invulnerability, creature chase and whether creatures notice you"}, {"movement.teleport", "Teleport and summon players"},
        {"movement.hidden", "Become invisible"}, {"movement.fly", "Enable no-clip flight"},
        {"moderate.announce", "Make world announcements"}, {"moderate.kick", "Disconnect players"},
        {"moderate.suspend", "Suspend accounts"}, {"moderate.ban", "Ban accounts permanently"}, {"moderate.unban", "Reinstate accounts"},
        {"names.manage", "Restrict character names and rename characters for them"},
        {"world.spawn", "Spawn, remove and control creatures and resources"}, {"world.edit", "Change nodes, plots and the world clock"},
        {"testing.run", "Run test plans and loadouts (requires all server powers)"},
        {"commands.raw", "Run unrestricted commands (requires all server powers)"},
        {"commands.dev", "Run development commands: test arenas, resets, bots, AI switches, dev guilds and elections"},
        {"server.save", "Save server state"},
        {"server.control", "Start, stop and restart the server and game"}, {"server.build", "Build and change server versions"},
        {"access.manage", "Manage console access and individual powers"}
    };
    return all;
}

const std::vector<std::string>& permission_roles() {
    static const std::vector<std::string> roles{"viewer", "investigator", "moderator", "gm", "developer", "admin"};
    return roles;
}

std::vector<std::string> effective_capabilities(const PermissionPolicy& policy) {
    const auto& roles = permission_roles();
    if (std::find(roles.begin(), roles.end(), policy.role) == roles.end()) return {};
    std::set<std::string> out;
    for (const auto& cap : capabilities()) {
        const bool investigate = cap.id == "investigate.logs" || cap.id == "investigate.records";
        const bool moderate = cap.id.starts_with("moderate.");
        const bool chat = cap.id == "chat.read" || cap.id == "chat.send";
        const bool gameplay = cap.id.starts_with("items.") || cap.id.starts_with("player.") || cap.id.starts_with("movement.") || cap.id.starts_with("world.");
        if (policy.role == "admin" || (policy.role == "developer" && cap.id != "access.manage") ||
            (policy.role == "gm" && (investigate || moderate || chat || gameplay || cap.id == "server.save" || cap.id == "names.manage")) ||
            (policy.role == "moderator" && (investigate || moderate || chat || cap.id == "movement.teleport" || cap.id == "movement.hidden" ||
                                            cap.id == "names.manage")) ||
            (policy.role == "investigator" && (investigate || cap.id == "chat.read"))) out.insert(cap.id);
    }
    for (const auto& cap : policy.allow) if (known_capability(cap)) out.insert(cap);
    for (const auto& cap : policy.deny) out.erase(cap);
    return {out.begin(), out.end()};
}

std::vector<std::string> command_base_capabilities(std::string_view name) {
    const auto* command = find_command(name);
    if (!command) return all_powers();
    std::vector<std::string> out;
    if (!command->capability.empty()) out = expanded(command->capability);
    if (command->dev) out.push_back("commands.dev");
    return out;
}

std::vector<std::string> command_capabilities(std::string_view line) {
    std::set<std::string> out;
    const auto parts = net::split_command_line(std::string(line));
    if (parts.empty()) return all_powers();
    for (const auto& part : parts) for (const auto& cap : one_command(part)) out.insert(cap);
    return {out.begin(), out.end()};
}

std::vector<std::string> rpc_capabilities(uint32_t field) {
    // Field identities come from the existing client-derived table, not a second list of numeric wire constants.
    const auto rpc = net::rpc::NetFunctionTable::find(field);
    if (!rpc || !rpc->net_server) return all_powers();
    if (rpc->name == "ServerGiveItemToPlayer") return {"items.give"};
    if (rpc->name == "ServerNoClip" || rpc->name == "ServerSetCanFly" || rpc->name == "ServerSetSpeed") return {"movement.fly"};
    if (rpc->name == "ServerShowGMTag" || rpc->name == "ServerToggleGMChat") return {"player.edit"};
    return all_powers();
}

std::vector<std::string> request_capabilities(std::string_view route, const nlohmann::json& body) {
    if (!body.is_object()) return all_powers();
    const auto string = [&](const char* key) { return body.contains(key) && body.at(key).is_string() ? body.at(key).get<std::string>() : std::string(); };
    if (route == "character") {
        const auto op = string("operation");
        if (op == "set_level" || op == "set_experience" || op == "set_leveling_experience") return {"player.level"};
        if (op == "set_gm_hidden") return {"movement.hidden"};
        if (op == "set_gm_no_clip") return {"movement.fly"};
        if (op == "teleport") return {"movement.teleport"};
        if (op == "set_health" || op == "set_mana" || op == "set_stamina") return {"player.vitals"};
        if (op == "set_name" || op == "set_gm_tag_visible" || op == "set_modifier" || op == "remove_modifiers") return {"player.edit"};
        return all_powers();
    }
    if (route == "inventory") {
        const auto op = string("operation");
        if (op == "grant_item") return {"items.give"};
        if (op == "delete_item" || op == "remove_item" || op == "clear_backpack" || op == "clear") return {"items.remove"};
        return all_powers();  // replacement/move/custom data can grant or alter arbitrary state
    }
    if (route != "console") return all_powers();
    const auto op = string("op");
    if (op.empty() || op == "player.line") return command_capabilities(string("line"));
    if (op == "gm.permissions.get" || op == "ops.list" || op == "commands.list" || op == "server.status" || op == "time.get" || op == "res.kinds" ||
        op == "rates.get" || op == "overrides.get" || op == "tuning.get") return {};
    // The operator's live rates, design overrides, and balance/auto-tuner switches (features/live_rates/net/live_rates_api.inl): economy-wide, so the server's own power.
    if (op == "rates.set" || op == "overrides.set" || op == "tuning.set") return {"server.control"};
    if (op == "gm.permissions.set") return {"access.manage"};
    if (op == "server.logs") return {"investigate.logs"};
    if (op == "gm.records.characters" || op == "gm.records.account_characters" || op == "gm.records.character" || op == "gm.records.inventory" ||
        op == "gm.records.ledger" || op == "gm.records.discrepancies" || op == "gm.records.sessions" || op == "gm.records.audit")
        return {"investigate.records"};
    if (op == "gm.records.rename") return {"player.edit"};
    // The anti-cheat cases (modules/anticheat/net/dev_api.cpp, docs/anticheat.md "Cases"): reading them is investigating records, marking one reviewed is a moderator's.
    if (op == "anticheat.cases" || op == "anticheat.case") return {"investigate.records"};
    if (op == "anticheat.review") return {"moderate.ban"};
    // Restricted names (features/gm_tools/net/gm_names_api.inl): reading the list or checking a name is part of managing them.
    if (op == "names.restrictions.list" || op == "names.restrictions.check" || op == "names.restrictions.add" ||
        op == "names.restrictions.remove" || op == "names.restrictions.matches") return {"names.manage"};
    if (op == "gm.records.experience") return {"player.level"};
    if (op == "gm.records.remove_item") return {"items.remove"};
    if (op == "world.snapshot" || op == "world.catalog" || op == "world.navmesh" || op == "world.navmesh_floor" || op == "testing.catalog" || op == "testing.state" || op == "testing.inventory" || op == "items.catalog" || op == "items.get") return {"investigate.records"};
    if (op == "testing.grant" || op == "testing.skill" || op == "testing.clear_bar") return {"player.edit"};
    if (op == "testing.cast" || op == "bot.control") return expanded("testing.run");
    if (op == "chat.list") return {"chat.read"};
    if (op == "chat.send") return {"chat.send"};
    if (op == "chat.filter.get" || op == "chat.filter.test") return {"access.manage"};
    if (op == "chat.filter.set") {
        if (body.contains("enabled") && body.at("enabled").is_boolean() && body.at("enabled").get<bool>() &&
            body.contains("rules") && body.at("rules").is_array())
            for (const auto& rule : body.at("rules"))
                if (rule.is_object() && rule.contains("enabled") && rule.at("enabled").is_boolean() && rule.at("enabled").get<bool>() &&
                    rule.contains("action") && rule.at("action").is_string() && rule.at("action") == "ban")
                    return {"access.manage", "moderate.ban"};
        return {"access.manage"};
    }
    if (op == "players.list" || op == "player.gm_status" || op == "node.info" || op == "res.info" || op == "res.near" || op == "res.times" || op == "bot.list")
        return {"investigate.records"};
    if (op == "player.give_item") return {"items.give"};
    if (op == "player.set_level") return {"player.level"};
    if (op == "player.set_hidden") return {"movement.hidden"};
    if (op == "player.set_fly") return {"movement.fly"};
    if (op == "player.flags") return {"player.god"};
    if (op == "player.heal" || op == "player.damage" || op == "player.kill" || op == "player.revive") return {"player.vitals"};
    if (op == "player.teleport") {
        if (body.contains("navmesh_proof")) return {"movement.teleport", "investigate.records"};
        return {"movement.teleport"};
    }
    if (op == "server.announce") return {"moderate.announce"};
    if (op == "server.save") return {"server.save"};
    if (op == "server.restart" || op == "server.cancel_restart") return {"server.control"};
    if (op == "player.kick" || op == "player.chatban" || op == "player.unchatban") return {"moderate.kick"};
    if (op == "player.chatbans") return {"investigate.records"};
    if (op == "player.moderate") {
        const auto status = string("status");
        if (status == "banned") return {"moderate.ban"};
        if (status == "suspended") return {"moderate.suspend"};
        if (status == "active") return {"moderate.unban"};
        return all_powers();
    }
    if (op == "res.harvest_as" || op == "bot.login") return expanded("testing.run");
    if ((op == "creature.spawn" || op == "res.spawn") && body.contains("navmesh_proof")) return {"world.spawn", "investigate.records"};
    if (op == "creature.spawn" || op == "creature.despawn" || op == "creature.despawn_area" || op == "creature.set_behaviour" ||
        op == "creature.kill" || op == "creature.kill_area" || op == "bot.logout" ||
        op == "res.spawn" || op == "res.respawn" || op == "res.despawn" || op == "res.deplete" || op == "res.area" || op == "res.reset") return {"world.spawn"};
    if (op == "node.set_stage" || op == "node.add_xp" || op == "node.build" || op == "node.set_plot" ||
        op == "time.set" || op == "time.freeze" || op == "time.speed") return {"world.edit"};
    return all_powers();
}

PermissionService::PermissionService(storage::pg::Database& database) : store_(database) {}

GmModes retain_authorized_modes(bool game_master, GmModes modes, const std::optional<PermissionPolicy>& policy) {
    if (!game_master) return modes; // ordinary QA characters can have flags deliberately set by an authorized operator
    const auto effective = policy ? effective_capabilities(*policy) : std::vector<std::string>{};
    const auto has = [&](const char* cap) { return std::find(effective.begin(), effective.end(), cap) != effective.end(); };
    if (!has("movement.hidden")) modes.hidden = false;
    if (!has("movement.fly")) modes.fly = false;
    if (!has("player.god")) { modes.god = false; modes.chased = true; modes.unnoticed = false; }
    return modes;
}

bool development_account_trusted(std::string_view ticket_account, bool dev_tools_on, std::string_view auth_mode) {
    return dev_tools_on && auth_mode == "allow" && ticket_account == net::kLocalAccount;
}

GmModes PermissionService::retain_modes(const std::string& account, bool game_master, GmModes modes) {
    if (!game_master) return modes;
    try { return retain_authorized_modes(true, modes, active_policy(account)); }
    catch (const std::exception&) { return retain_authorized_modes(true, modes, std::nullopt); }
}

std::optional<PermissionPolicy> PermissionService::active_policy(const std::string& account) {
    return store_.active(account);
}

bool PermissionService::session_proof_matches(const std::string& account, const std::string& role, const std::string& proof) {
    try { return store_.session_proof_matches(account, role, proof); }
    catch (const std::exception&) { return false; }
}

std::vector<std::string> PermissionService::effective(const std::string& account) {
    try {
        if (const auto policy = active_policy(account)) return effective_capabilities(*policy);
    } catch (const std::exception&) {}
    return {};
}

bool holds_all(const std::vector<std::string>& effective, const std::vector<std::string>& required) {
    return std::all_of(required.begin(), required.end(), [&](const auto& cap) {
        return std::find(effective.begin(), effective.end(), cap) != effective.end();
    });
}

std::vector<std::string> PermissionService::missing(const std::string& account, const std::vector<std::string>& required) {
    std::vector<std::string> effective;
    try {
        if (const auto policy = active_policy(account)) effective = effective_capabilities(*policy);
    } catch (const std::exception&) {}  // no policy readable: every power is missing
    std::vector<std::string> out;
    for (const auto& cap : required)
        if (std::find(effective.begin(), effective.end(), cap) == effective.end()) out.push_back(cap);
    return out;
}

bool PermissionService::allows(const std::string& account, std::string_view capability) {
    return allows_all(account, {std::string(capability)});
}

bool PermissionService::allows_all(const std::string& account, const std::vector<std::string>& required) {
    try {
        const auto policy = active_policy(account);
        if (!policy) return false;
        const auto effective = effective_capabilities(*policy);
        return std::all_of(required.begin(), required.end(), [&](const auto& cap) {
            return std::find(effective.begin(), effective.end(), cap) != effective.end();
        });
    } catch (const std::exception&) { return false; }  // a missing grant, migration, outage or malformed row never grants a power
}

bool PermissionService::command_visible(const std::string& account, std::string_view name) {
    return allows_all(account, command_base_capabilities(name));
}

bool PermissionService::command_allowed(const std::string& account, std::string_view part) { return allows_all(account, command_capabilities(part)); }
bool PermissionService::rpc_allowed(const std::string& account, uint32_t field) { return allows_all(account, rpc_capabilities(field)); }
bool PermissionService::request_allowed(const std::string& account, std::string_view route, const nlohmann::json& body) {
    return allows_all(account, request_capabilities(route, body));
}

nlohmann::json PermissionService::view(const std::string& username) {
    if (username.size() > 32 || !std::all_of(username.begin(), username.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '.' || c == '_' || c == '-'; }))
        return {{"ok", false}, {"code", "bad_params"}, {"error", "Give an account username"}};
    auto users = nlohmann::json::object();
    for (const auto& policy : store_.view(username)) users[lower(policy.username)] = policy_json(policy);
    auto caps = nlohmann::json::array();
    for (const auto& cap : capabilities()) caps.push_back({{"id", cap.id}, {"label", cap.label}});
    return {{"ok", true}, {"roles", permission_roles()}, {"capabilities", std::move(caps)}, {"policy", {{"users", std::move(users)}}}};
}

nlohmann::json PermissionService::save(const std::string& username, const std::string& role,
                                    const std::vector<std::string>& allow, const std::vector<std::string>& deny,
                                    uint64_t expected_revision, const std::string& actor_account) {
    const auto bad = [](const char* why) { return nlohmann::json{{"ok", false}, {"code", "bad_params"}, {"error", why}}; };
    if (username.empty() || username.size() > 32 || !std::all_of(username.begin(), username.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '.' || c == '_' || c == '-'; })) return bad("Give an existing account username");
    const auto& roles = permission_roles();
    if (std::find(roles.begin(), roles.end(), role) == roles.end() || allow.size() > capabilities().size() || deny.size() > capabilities().size() ||
        !std::all_of(allow.begin(), allow.end(), known_capability) || !std::all_of(deny.begin(), deny.end(), known_capability) ||
        expected_revision > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return bad("A known role, capabilities and nonnegative revision are required");
    const auto result = store_.save(username, role, allow, deny, expected_revision, actor_account);
    if (result.contains("error")) {
        const auto code = result.at("error").get<std::string>();
        return {{"ok", false}, {"code", code}, {"error", code == "conflict" ? "Permissions changed; refresh before saving" :
                                                        code == "forbidden" ? "Permission management is no longer allowed" : "No active account with that username"}};
    }
    const auto rows = store_.view(username);
    if (rows.size() != 1) return {{"ok", false}, {"code", "unavailable"}, {"error", "Saved permissions could not be read"}};
    return {{"ok", true}, {"username", rows.front().username}, {"permissions", policy_json(rows.front())}};
}

}  // namespace aoc::gm_tools
