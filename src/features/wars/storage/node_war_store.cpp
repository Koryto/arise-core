#include "features/wars/storage/node_war_store.h"

#include <string>

namespace aoc::storage::pg {
namespace {

std::string id(int64_t value) { return std::to_string(static_cast<uint64_t>(value)); }

}  // namespace

NodeWarStore::Loaded NodeWarStore::load(int64_t since) {
    auto session = database_.session();
    Loaded out;
    const auto wars = session.exec(
        "select war_guid, war_record, declaring_node, target_node, phase, started_at, phase_started_at, ended_at,"
        " declaring_score, target_score, declaring_phase_score, target_phase_score, end_reason, surrendering_node"
        " from node.node_wars order by started_at, war_guid");
    for (int row = 0; row < wars.rows(); ++row) {
        aoc::wars::NodeWar war;
        if (const auto guid = aoc::wars::parse_war_guid(wars.text(row, 0))) war.guid = *guid;
        else continue;
        war.record = wars.identifier(row, 1);
        war.declaring = static_cast<int64_t>(wars.identifier(row, 2));
        war.target = static_cast<int64_t>(wars.identifier(row, 3));
        war.phase = static_cast<uint8_t>(wars.integer(row, 4));
        war.started = wars.integer(row, 5);
        war.phase_started = wars.integer(row, 6);
        war.ended = wars.integer(row, 7);
        war.declaring_score = static_cast<int>(wars.integer(row, 8));
        war.target_score = static_cast<int>(wars.integer(row, 9));
        war.declaring_phase_score = static_cast<int>(wars.integer(row, 10));
        war.target_phase_score = static_cast<int>(wars.integer(row, 11));
        war.end_reason = static_cast<aoc::wars::WarEndReason>(wars.integer(row, 12));
        war.surrendering = static_cast<int64_t>(wars.identifier(row, 13));
        out.wars.push_back(war);
    }
    const auto charges = session.exec(
        "select node_guid, spent_at from node.node_war_charges where spent_at >= $1 order by spent_at",
        {std::to_string(since)});
    for (int row = 0; row < charges.rows(); ++row)
        out.charges_spent.emplace_back(static_cast<int64_t>(charges.identifier(row, 0)), charges.integer(row, 1));
    return out;
}

void NodeWarStore::save(const aoc::wars::NodeWar& war) {
    auto session = database_.session();
    session.exec(
        // Migration 176: node.war_save, the row made or its phase, scores and end replaced.
        "select node.war_save($1::text, $2::numeric, $3::numeric, $4::numeric, $5::smallint, $6::bigint, $7::bigint, $8::bigint, $9::integer,"
        " $10::integer, $11::integer, $12::integer, $13::smallint, $14::numeric)",
        {aoc::wars::to_string(war.guid), std::to_string(war.record), id(war.declaring), id(war.target),
         std::to_string(war.phase), std::to_string(war.started), std::to_string(war.phase_started),
         std::to_string(war.ended), std::to_string(war.declaring_score), std::to_string(war.target_score),
         std::to_string(war.declaring_phase_score), std::to_string(war.target_phase_score),
         std::to_string(static_cast<int>(war.end_reason)), id(war.surrendering)});
}

void NodeWarStore::spend_charge(int64_t node, int64_t when) {
    auto session = database_.session();
    session.exec("select node.war_charge_insert($1::numeric, $2::bigint)",  // migration 176
                 {id(node), std::to_string(when)});
}

}  // namespace aoc::storage::pg
