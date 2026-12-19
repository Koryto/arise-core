#include "features/elections/storage/mayor_election_store.h"

#include <string>

#include <nlohmann/json.hpp>

namespace aoc::elections {
namespace {

std::string node_text(int64_t node) { return std::to_string(static_cast<uint64_t>(node)); }

}  // namespace

std::map<int64_t, MayorElection> MayorElectionStore::load_all() {
    auto session = database_.session();
    std::map<int64_t, MayorElection> out;
    const auto rows = session.exec(
        "select node_guid, state, kind, unscheduled, first_term_too_short, phase_started_at, phase_ends_at,"
        " registration_start, election_start, election_end, results_at,"
        " result_winner_id, result_winner_name, result_votes, result_decided_at from node.mayor_elections");
    for (int row = 0; row < rows.rows(); ++row) {
        MayorElection e;
        e.node = static_cast<int64_t>(rows.identifier(row, 0));
        e.state = static_cast<MayorElectionState>(rows.integer(row, 1));
        e.kind = static_cast<CycleKind>(rows.integer(row, 2));
        e.unscheduled = rows.boolean(row, 3);
        e.first_term_too_short = rows.boolean(row, 4);
        e.phase_started_at = rows.integer(row, 5);
        e.phase_ends_at = rows.integer(row, 6);
        e.registration_start = rows.integer(row, 7);
        e.election_start = rows.integer(row, 8);
        e.election_end = rows.integer(row, 9);
        e.results_at = rows.integer(row, 10);
        if (!rows.null(row, 11))
            e.last_result = ElectionResult{rows.text(row, 11), rows.text(row, 12), static_cast<int32_t>(rows.integer(row, 13)),
                                           rows.integer(row, 14)};
        out[e.node] = std::move(e);
    }
    const auto candidates = session.exec(
        "select node_guid, character_id, name, account, registered_at from node.mayor_candidates order by node_guid, position");
    for (int row = 0; row < candidates.rows(); ++row) {
        const auto it = out.find(static_cast<int64_t>(candidates.identifier(row, 0)));
        if (it == out.end()) continue;  // the foreign key keeps this from happening
        it->second.candidates.push_back(
            {candidates.text(row, 1), candidates.text(row, 2), candidates.text(row, 3), candidates.integer(row, 4)});
    }
    const auto ballots = session.exec(
        "select node_guid, voter_id, account, array_to_json(ranked)::text, cast_at from node.mayor_ballots"
        " order by node_guid, position");
    for (int row = 0; row < ballots.rows(); ++row) {
        const auto it = out.find(static_cast<int64_t>(ballots.identifier(row, 0)));
        if (it == out.end()) continue;
        it->second.ballots.push_back({ballots.text(row, 1), ballots.text(row, 2),
                                      nlohmann::json::parse(ballots.text(row, 3)).get<std::vector<std::string>>(),
                                      ballots.integer(row, 4)});
    }
    return out;
}

void MayorElectionStore::save(const MayorElection& e) {
    // The candidates and ballots go in as one JSON array each (jsonb_to_recordset), so a vote is one call whatever the node's
    // size; `position` keeps registration and cast order.
    auto candidates = nlohmann::json::array();
    for (size_t i = 0; i < e.candidates.size(); ++i) {
        const auto& c = e.candidates[i];
        candidates.push_back({{"position", i}, {"character_id", c.character_id}, {"name", c.name}, {"account", c.account},
                              {"registered_at", c.registered_at}});
    }
    auto ballots = nlohmann::json::array();
    for (size_t i = 0; i < e.ballots.size(); ++i) {
        const auto& b = e.ballots[i];
        ballots.push_back({{"position", i}, {"voter_id", b.voter_id}, {"account", b.account}, {"ranked", b.ranked},
                           {"cast_at", b.cast_at}});
    }
    using storage::pg::Parameter;
    const auto& result = e.last_result;
    auto session = database_.session();
    // Migration 171: node.mayor_election_save replaces the row, the candidates and the ballots in one call.
    session.exec(
        "select node.mayor_election_save($1::numeric, $2::smallint, $3::smallint, $4::boolean, $5::boolean, $6::bigint, $7::bigint, $8::bigint,"
        " $9::bigint, $10::bigint, $11::bigint, $12::text, $13::text, $14::integer, $15::bigint, $16::jsonb, $17::jsonb)",
        {node_text(e.node), std::to_string(static_cast<int>(e.state)), std::to_string(static_cast<int>(e.kind)),
         e.unscheduled ? "true" : "false", e.first_term_too_short ? "true" : "false", std::to_string(e.phase_started_at),
         std::to_string(e.phase_ends_at), std::to_string(e.registration_start), std::to_string(e.election_start),
         std::to_string(e.election_end), std::to_string(e.results_at),
         result ? Parameter(result->winner_id) : Parameter{}, result ? Parameter(result->winner_name) : Parameter{},
         result ? Parameter(std::to_string(result->votes)) : Parameter{},
         result ? Parameter(std::to_string(result->decided_at)) : Parameter{}, candidates.dump(), ballots.dump()});
}

void MayorElectionStore::remove(int64_t node) {
    auto session = database_.session();
    // Migration 171: node.mayor_election_delete; the candidates and ballots go with the row (on delete cascade).
    session.exec("select node.mayor_election_delete($1::numeric)", {node_text(node)});
}

}  // namespace aoc::elections
