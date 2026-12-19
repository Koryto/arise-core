#pragma once
// Where MayorElections keeps each node's election (data/mayor_election.h). Retail persists it in FNodeData.MayorElectionData
// (client type layout); the server's store is MayorElectionStore (storage/mayor_election_store.h,
// migration 130). A node with no stored row is rebuilt at start from the mayors and the level times
// (docs/mayor-elections.md section 6). InMemoryMayorElectionRepository is the tests' store.
#include "features/elections/data/mayor_election.h"

#include <cstdint>
#include <map>

namespace aoc::elections {

class IMayorElectionRepository {
public:
    virtual ~IMayorElectionRepository() = default;
    /// Every node's election as stored; throws when the store cannot answer.
    virtual std::map<int64_t, MayorElection> load_all() = 0;
    /// The election whole -- its row, its candidates and its ballots -- replacing what was stored (one transaction in a
    /// database store). Throws when the store cannot take it.
    virtual void save(const MayorElection& election) = 0;
    /// The node holds no election any more (it fell below Village).
    virtual void remove(int64_t node) = 0;
};

/// Kept for the process' life only.
class InMemoryMayorElectionRepository final : public IMayorElectionRepository {
public:
    std::map<int64_t, MayorElection> load_all() override { return rows_; }
    void save(const MayorElection& election) override { rows_[election.node] = election; }
    void remove(int64_t node) override { rows_.erase(node); }

private:
    std::map<int64_t, MayorElection> rows_;
};

}  // namespace aoc::elections
