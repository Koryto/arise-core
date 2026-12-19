#pragma once
// MayorElectionStore: IMayorElectionRepository on Postgres (migration 130, docs/mayor-elections.md section 6). One row per
// Village+ node in node.mayor_elections, its candidates in node.mayor_candidates and its ballots in node.mayor_ballots, in
// registration and cast order. A save replaces the node's three parts in one transaction, so a restart during a
// registration or a vote finds every candidate and ballot saved before it (a save that fails is logged by
// MayorElections::save and leaves the stored rows as they were). Not kept: retry_at and
// count_attempts (MayorElection), which a start rebuilds.
#include "features/elections/storage/mayor_election_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::elections {

class MayorElectionStore final : public IMayorElectionRepository {
public:
    explicit MayorElectionStore(storage::pg::Database& database) : database_(database) {}

    std::map<int64_t, MayorElection> load_all() override;
    void save(const MayorElection& election) override;
    void remove(int64_t node) override;

private:
    storage::pg::Database& database_;
};

}  // namespace aoc::elections
