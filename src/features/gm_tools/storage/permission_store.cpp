#include "features/gm_tools/storage/permission_store.h"
#include "features/accounts/data/session_token.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string_view>

namespace aoc::gm_tools {
namespace {

PermissionPolicy policy_of(const nlohmann::json& row) {
    PermissionPolicy out;
    out.username = row.at("username").get<std::string>();
    out.role = row.at("role").get<std::string>();
    out.allow = row.at("allow").get<std::vector<std::string>>();
    out.deny = row.at("deny").get<std::vector<std::string>>();
    out.revision = row.at("revision").get<uint64_t>();
    return out;
}

bool account_id(std::string_view value) {
    if (value.size() != 32 && value.size() != 36) return false;
    for (size_t at = 0; at < value.size(); ++at)
        if (value.size() == 36 && (at == 8 || at == 13 || at == 18 || at == 23)) {
            if (value[at] != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(value[at]))) return false;
    return true;
}

}  // namespace

PermissionStore::PermissionStore(storage::pg::Database& database) : database_(database) {}

bool PermissionStore::session_proof_matches(const std::string& account, const std::string& role, const std::string& proof) {
    if (!account_id(account) || (role != "viewer" && role != "gm" && role != "admin")) return false;
    if (proof.starts_with("h1.")) {
        if (proof.size() != 46 || !std::all_of(proof.begin() + 3, proof.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        })) return false;
        auto session = database_.session();
        return session.exec("select account.gm_hosted_proof_matches($1::bytea,$2::uuid,$3)",
            {aoc::accounts::sha256_bytea(proof), account, role}).boolean(0, 0);
    }
    const auto token = aoc::accounts::parse_token(proof);
    if (!token) return false;
    auto session = database_.session();
    return session.exec("select account.gm_session_matches($1::uuid,$2::bytea,$3::uuid)",
        {aoc::accounts::session_uuid(*token), aoc::accounts::secret_hash_bytea(*token), account}).boolean(0, 0);
}

std::optional<PermissionPolicy> PermissionStore::active(const std::string& account) {
    if (!account_id(account)) return std::nullopt;
    auto session = database_.session();
    const auto row = session.exec("select account.gm_permissions_of($1::uuid)", {account});
    if (row.empty() || row.null(0, 0)) return std::nullopt;
    return policy_of(nlohmann::json::parse(row.text(0, 0)));
}

std::vector<PermissionPolicy> PermissionStore::view(const std::string& username) {
    auto session = database_.session();
    const auto rows = session.exec("select account.gm_permissions_view($1)", {username});
    std::vector<PermissionPolicy> out;
    if (rows.empty() || rows.null(0, 0)) return out;
    for (const auto& row : nlohmann::json::parse(rows.text(0, 0))) out.push_back(policy_of(row));
    return out;
}

nlohmann::json PermissionStore::save(const std::string& username, const std::string& role,
                                    const std::vector<std::string>& allow, const std::vector<std::string>& deny,
                                    uint64_t revision, const std::string& actor_account) {
    if (!actor_account.empty() && !account_id(actor_account)) throw std::invalid_argument("Invalid policy actor");
    auto session = database_.session();
    const auto row = session.exec("select account.gm_permissions_save($1,$2,$3::jsonb,$4::jsonb,$5::bigint,$6::uuid)",
        {username, role, nlohmann::json(allow).dump(), nlohmann::json(deny).dump(), std::to_string(revision),
         actor_account.empty() ? storage::pg::Parameter{} : storage::pg::Parameter(actor_account)});
    return nlohmann::json::parse(row.text(0, 0));
}

}  // namespace aoc::gm_tools
