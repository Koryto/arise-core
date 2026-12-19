#pragma once
// A node's mayoral commissions (world::NodeMayorCommissions, migrations 21, 112 and 134, docs/mayor-commissions.md "State"): the
// hand, the active and the cooling commissions, the node boons (kind 'boon': record_id the NodeModification, time its end), the
// war tokens (kind 'war_token': record_id the FWarRecordV2, time the completion that gave it), and
// when the hand was drawn. The "domain object in, one
// transaction per write" shape of NodePlotStore; a node with no rows has never been asked (an empty hand, drawn on
// first use). A cooling row's `completions` is its `completed` flag (1: the commission reached its completion count; 0 or
// null: it ran out), the active rows' column otherwise unused there.
#include "features/commissions/data/mayor_commission_state.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>

namespace aoc::storage::pg {

class MayorCommissionStore {
public:
    explicit MayorCommissionStore(Database& database) : database_(database) {}

    /// Every stored node.
    std::map<int64_t, aoc::world::NodeMayorCommissions> load_all();

    /// Replaces the node's rows with `state`, in one transaction.
    void save(int64_t node, const aoc::world::NodeMayorCommissions& state);

    /// The same rows on a transaction the caller already opened, with none of its own: a purchase stores the new
    /// state and takes its price from the node's treasury (NodePlotStore::debit_copper) together.
    static void write(Session& session, int64_t node, const aoc::world::NodeMayorCommissions& state);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
