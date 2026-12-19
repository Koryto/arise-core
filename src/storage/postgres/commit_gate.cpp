// The header's own file comment explains the thing.
#include "storage/postgres/commit_gate.h"

#include <stdexcept>

namespace aoc::storage::pg {

std::string commit_gate_key(std::string_view prefix, const std::string& id, std::string_view empty_id_message) {
    if (id.empty()) throw std::invalid_argument(std::string(empty_id_message));
    std::string key(prefix);
    key += id;
    return key;
}

void lock_commit_gate(Session& session, const std::string& key) {
    session.exec("select pg_advisory_xact_lock(hashtextextended($1, 0))", {key});
}

bool try_lock_commit_gate(Session& session, const std::string& key) {
    return session.exec("select pg_try_advisory_xact_lock(hashtextextended($1, 0))", {key}).boolean(0, 0);
}

}  // namespace aoc::storage::pg
