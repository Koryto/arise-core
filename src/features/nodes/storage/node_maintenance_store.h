#pragma once
// A node's building maintenance, settled in the database (migration 205, docs/settlement-building-boons.md "Maintenance"): one call
// bills a node's buildings for one due instant -- the copper from the treasury, the items from the stockpile, all or nothing per
// building -- and keeps a row per building in node.maintenance_charges, paid or missed. Both functions are definers the server may
// execute (storage/postgres/schema.h server_callable_functions()); the table itself is read through the second.
#include "features/nodes/data/node_maintenance.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <vector>

namespace aoc::storage::pg {

class NodeMaintenanceStore {
public:
    explicit NodeMaintenanceStore(Database& database) : database_(database) {}

    /// node.maintenance_charge: bills `node` for the due instant `due_at` with `bill` (at least one line) in ONE transaction. A line is
    /// paid when its copper is within the treasury and every item within the stockpile, and then both leave (the copper as one
    /// 'node_maintenance' ledger row for the whole pass); a line that is not is recorded as missed and takes nothing. A node already
    /// billed for `due_at` -- a restart, a second session -- gets its recorded lines back and loses nothing more. The treasury never goes
    /// negative. Throws DatabaseError when the call fails; nothing is stored then.
    aoc::world::MaintenanceCharge charge(int64_t node, int64_t due_at, const std::vector<aoc::world::MaintenanceLine>& bill);

    /// node.maintenance_latest: per node, the last due instant it was billed at and how that went. Throws DatabaseError.
    std::map<int64_t, aoc::world::MaintenanceOutcome> latest();

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
