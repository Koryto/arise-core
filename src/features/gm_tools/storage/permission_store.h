#pragma once
// The account's one durable GM policy. The app and the game read these same
// rows; an absent policy is a viewer, never an implicit grant from a GM flag.
#include "storage/postgres/connection.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::gm_tools {

struct PermissionPolicy {
    std::string username;
    std::string role = "viewer";
    std::vector<std::string> allow, deny;
    uint64_t revision = 0;
};

class PermissionStore {
public:
    explicit PermissionStore(storage::pg::Database& database);
    std::optional<PermissionPolicy> active(const std::string& account);
    bool session_proof_matches(const std::string& account, const std::string& role, const std::string& proof);
    std::vector<PermissionPolicy> view(const std::string& username);
    nlohmann::json save(const std::string& username, const std::string& role,
                       const std::vector<std::string>& allow, const std::vector<std::string>& deny,
                       uint64_t revision, const std::string& actor_account);
private:
    storage::pg::Database& database_;
};

}  // namespace aoc::gm_tools
