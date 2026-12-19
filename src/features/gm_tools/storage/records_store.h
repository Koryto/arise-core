#pragma once
#include "storage/postgres/connection.h"
#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <stdexcept>

namespace aoc::gm_tools {

class RecordsAccessDenied : public std::invalid_argument {
public:
    using std::invalid_argument::invalid_argument;
};

// Operator-facing reads of saved state. This never writes a character or an inventory.
struct RecordsQuery {
    std::string view = "characters", character, instance, search, cursor, kind;
    uint32_t limit = 50;
    bool include_addresses = false;
};
void validate_records_query(const RecordsQuery& query);
bool records_hex_id(const std::string& value);
class RecordsStore {
public:
    explicit RecordsStore(storage::pg::Database& database);
    // Empty principal is reserved for the trusted local file tool, never a live request.
    nlohmann::json read(const RecordsQuery& query, const std::string& principal);
    void audit(const std::string& principal, const std::string& character, const std::string& action,
               const std::string& reason, const std::string& outcome, const nlohmann::json& change);
private:
    storage::pg::Database& database_;
};
}  // namespace aoc::gm_tools
