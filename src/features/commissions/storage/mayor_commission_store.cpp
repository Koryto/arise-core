#include "features/commissions/storage/mayor_commission_store.h"

#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_hex.h"
#include "world/game_clock.h"

#include <nlohmann/json.hpp>

#include <stdexcept>

namespace aoc::storage::pg {

namespace {
constexpr const char* kHand = "hand";
constexpr const char* kActive = "active";
constexpr const char* kCooling = "cooling";
constexpr const char* kBoon = "boon";  // migration 112
constexpr const char* kWarToken = "war_token";  // migration 134

// Every time here (the hand's refill, each row's `time`) is kept in Unix seconds (migration 232) and held on the
// synchronized clock (world/game_clock.h).
int64_t from_unix(int64_t stored) { return static_cast<int64_t>(aoc::world::GameClock::from_unix(static_cast<double>(stored))); }
int64_t to_unix(int64_t clock) { return static_cast<int64_t>(aoc::world::GameClock::to_unix(static_cast<double>(clock))); }
}  // namespace

std::map<int64_t, aoc::world::NodeMayorCommissions> MayorCommissionStore::load_all() {
    auto session = database_.session();
    std::map<int64_t, aoc::world::NodeMayorCommissions> out;
    const auto hands = session.exec("select node_id, refilled_at from node_mayor_commission_hands");
    for (int row = 0; row < hands.rows(); ++row) out[hands.integer(row, 0)].hand_refilled_at = from_unix(hands.integer(row, 1));
    const auto rows = session.exec(
        "select node_id, kind, record_id, instance_guid, time, completions, supercharged from node_mayor_commissions"
        " order by node_id, kind, seq");
    for (int row = 0; row < rows.rows(); ++row) {
        auto& node = out[rows.integer(row, 0)];
        const auto kind = rows.text(row, 1);
        const auto record = rows.identifier(row, 2);
        if (kind == kHand) {
            node.hand.push_back(record);
        } else if (kind == kActive) {
            const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(rows.text(row, 3));
            if (!guid) throw DatabaseError("node_mayor_commissions: an active row has no instance guid");
            node.active.push_back({*guid, record, from_unix(rows.integer(row, 4)), static_cast<int32_t>(rows.integer(row, 5)),
                                   rows.boolean(row, 6)});
        } else if (kind == kCooling) {
            // `completions` of a cooling row says whether it was completed (1) or ran out (0 or null: rows from before).
            node.cooling.push_back({record, from_unix(rows.integer(row, 4)), !rows.null(row, 5) && rows.integer(row, 5) != 0});
        } else if (kind == kBoon) {
            node.boons.push_back({record, from_unix(rows.integer(row, 4))});  // record_id holds the NodeModification, time its end
        } else if (kind == kWarToken) {
            // `completions` of a war_token row marks whether a war was declared with it (1: spent; 0 or null: available).
            node.war_tokens.push_back({record, from_unix(rows.integer(row, 4)), !rows.null(row, 5) && rows.integer(row, 5) != 0});
        } else {
            throw DatabaseError("node_mayor_commissions: unknown kind " + kind);
        }
    }
    return out;
}

void MayorCommissionStore::save(int64_t node, const aoc::world::NodeMayorCommissions& state) {
    auto session = database_.session();
    Transaction transaction(session);
    write(session, node, state);
    transaction.commit();
}

void MayorCommissionStore::write(Session& session, int64_t node, const aoc::world::NodeMayorCommissions& state) {
    // Migration 177: node.mayor_commissions_save replaces the hand's refill time and every row in one call.
    auto rows = nlohmann::json::array();
    const auto row = [&](const char* kind, size_t seq, uint64_t record) {
        rows.push_back({{"kind", kind}, {"seq", seq}, {"record_id", record}});
        return &rows.back();
    };
    for (size_t i = 0; i < state.hand.size(); ++i) row(kHand, i, state.hand[i]);
    for (size_t i = 0; i < state.active.size(); ++i) {
        const auto& a = state.active[i];
        auto& r = *row(kActive, i, a.record);
        r["instance_guid"] = aoc::protocol::emit::GuidHex::format(a.instance_guid);
        r["time"] = to_unix(a.expiration);
        r["completions"] = a.completions;
        r["supercharged"] = a.supercharged;
    }
    for (size_t i = 0; i < state.cooling.size(); ++i) {
        const auto& c = state.cooling[i];
        auto& r = *row(kCooling, i, c.record);
        r["time"] = to_unix(c.cooldown_end);
        r["completions"] = c.completed ? 1 : 0;
    }
    for (size_t i = 0; i < state.boons.size(); ++i) {
        const auto& b = state.boons[i];
        (*row(kBoon, i, b.mod))["time"] = to_unix(b.until);
    }
    for (size_t i = 0; i < state.war_tokens.size(); ++i) {
        const auto& t = state.war_tokens[i];
        auto& r = *row(kWarToken, i, t.war);
        r["time"] = to_unix(t.granted_at);
        if (t.spent) r["completions"] = 1;
    }
    session.exec("select node.mayor_commissions_save($1::bigint, $2::bigint, $3::jsonb)",
                 {std::to_string(node), std::to_string(to_unix(state.hand_refilled_at)), rows.dump()});
}

}  // namespace aoc::storage::pg
