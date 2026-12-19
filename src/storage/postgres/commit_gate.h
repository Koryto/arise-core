// The commit gate: the transaction-scoped advisory lock that pairs a save with the read-back after a lost answer (audit ECON-02).
// A save takes it (lock_commit_gate) after its statements and before COMMIT, so it is held to the COMMIT; the read-back takes it
// without waiting (try_lock_commit_gate) before it reads, so a COMMIT whose answer was lost cannot land after that read. One gate
// per thing it guards, named by a prefix of its own: the inventory's is item.inventory_commit (PostgresInventoryRepository), a loot
// pile's is item.loot_pile_commit (LootPileStore), and a prefix keeps the two apart from each other and from every other advisory
// lock user. The key is hashed by the server (hashtextextended), so a prefix is all a new user of the gate has to pick.
#pragma once

#include "storage/postgres/connection.h"

#include <string>
#include <string_view>

namespace aoc::storage::pg {

/// The gate's key: `prefix` followed by `id`. An empty `id` is std::invalid_argument(`empty_id_message`), thrown before any statement goes out.
std::string commit_gate_key(std::string_view prefix, const std::string& id, std::string_view empty_id_message);

/// Takes the gate, waiting for whoever holds it, and keeps it to the end of the session's transaction.
void lock_commit_gate(Session& session, const std::string& key);

/// Takes the gate without waiting; false while another transaction holds it. Kept to the end of the session's transaction when it is true.
bool try_lock_commit_gate(Session& session, const std::string& key);

}  // namespace aoc::storage::pg
