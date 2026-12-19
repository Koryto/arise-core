#pragma once
// Account powers shared by every GM entry point. These decisions live on the
// server, so a chat command, RPC or second console cannot bypass an app denial.
#include "features/gm_tools/storage/permission_store.h"

#include <cstdint>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::gm_tools {

struct Capability { std::string id, label; };
const std::vector<Capability>& capabilities();
const std::vector<std::string>& permission_roles();
std::vector<std::string> effective_capabilities(const PermissionPolicy& policy);
std::vector<std::string> command_capabilities(std::string_view part);
/// The powers to see and use a command's plainest form (its catalog capability, plus commands.dev for a dev command);
/// what `!help`, the GM console's command list and `commands.list` filter by. Every power when the name is unknown.
std::vector<std::string> command_base_capabilities(std::string_view name);
std::vector<std::string> request_capabilities(std::string_view route, const nlohmann::json& body);
std::vector<std::string> rpc_capabilities(uint32_t field);
inline constexpr auto kModeRecheckInterval = std::chrono::seconds(5);
struct GmModes { bool hidden = false, fly = false, god = false, chased = true, unnoticed = false; };
/// Whether `effective` (PermissionService::effective) holds every power of `required`.
bool holds_all(const std::vector<std::string>& effective, const std::vector<std::string>& required);
GmModes retain_authorized_modes(bool game_master, GmModes modes, const std::optional<PermissionPolicy>& policy);

/// True for the development account's own connection on a local development instance, whose in-game GM line,
/// GM RPCs, mod item grants and GM modes then pass on the character's GM flag alone, as every GM's did before
/// migration 109 (docs/gm-tools.md "The development account"). AOC_AUTH=allow binds a lobby stream without a game
/// token to the development account, and its entry tickets carry net::kLocalAccount ("local"): an account no
/// policy can name, since PermissionStore::active reads only an account uuid. `ticket_account` is the redeemed
/// ticket's account (ClientState::account), never a claim from a request. False unless the instance runs the dev
/// tools (`dev_tools_on`: a dev build started with AOC_DEV_TOOLS=1) AND `auth_mode` is "allow", so a live build,
/// AOC_DEV_TOOLS=0, AOC_AUTH=require and every real account keep the account powers.
bool development_account_trusted(std::string_view ticket_account, bool dev_tools_on, std::string_view auth_mode);

class PermissionService {
public:
    explicit PermissionService(storage::pg::Database& database);
    std::optional<PermissionPolicy> active_policy(const std::string& account);
    bool session_proof_matches(const std::string& account, const std::string& role, const std::string& proof);
    bool allows(const std::string& account, std::string_view capability);
    bool allows_all(const std::string& account, const std::vector<std::string>& required);
    /// The account's effective powers, read once (empty when it has no readable policy): for a caller that checks
    /// many commands at a time (!help, commands.list) with `holds_all`.
    std::vector<std::string> effective(const std::string& account);
    /// The powers of `required` the account does not hold (all of them when it has no readable policy).
    std::vector<std::string> missing(const std::string& account, const std::vector<std::string>& required);
    bool command_allowed(const std::string& account, std::string_view part);
    /// Whether the account may see and use `name`'s plainest form (command_base_capabilities).
    bool command_visible(const std::string& account, std::string_view name);
    bool rpc_allowed(const std::string& account, uint32_t field);
    bool request_allowed(const std::string& account, std::string_view route, const nlohmann::json& body);
    GmModes retain_modes(const std::string& account, bool game_master, GmModes modes);
    nlohmann::json view(const std::string& username = "");
    nlohmann::json save(const std::string& username, const std::string& role,
                        const std::vector<std::string>& allow, const std::vector<std::string>& deny,
                        uint64_t expected_revision, const std::string& actor_account = "");
private:
    PermissionStore store_;
};

}  // namespace aoc::gm_tools
