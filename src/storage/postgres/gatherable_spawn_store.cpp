// Holds the bodies moved out of gatherable_spawn_store.h.
// The header's own file comment explains the thing.
#include "storage/postgres/gatherable_spawn_store.h"

#include "world/game_clock.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <utility>

namespace aoc::storage::pg {

// due_at, remove_at and replace_at hold real timestamps (Unix seconds, migration 232); the records carry them on the
// synchronized clock (world/game_clock.h).
using aoc::world::GameClock;

GatherableSpawnSnapshot GatherableSpawnStore::load() {
        auto session = database_.session();
        GatherableSpawnSnapshot snapshot;
        {
            const auto result = session.exec(
                "select spawner_id, rarity, quota, extract(epoch from due_at), coalesce(fill, 0) from gatherable_spawn_rows");
            snapshot.rows.reserve(static_cast<size_t>(result.rows()));
            for (int i = 0; i < result.rows(); ++i)
                snapshot.rows.push_back({result.identifier(i, 0), static_cast<uint8_t>(result.integer(i, 1)),
                                         static_cast<int32_t>(result.integer(i, 2)), GameClock::from_unix(result.real(i, 3)), result.real(i, 4)});
        }
        {
            const auto result = session.exec(
                "select placement_id, spawner_id, rarity, def_id, foliage_name, foliage_number, uuid_name,"
                "  uuid_number, instance_key, harvested, extract(epoch from remove_at),"
                "  extract(epoch from replace_at)"
                " from gatherable_spawns order by placement_id");  // the first of a cluster in the snapshot is the one a restore keeps (spacing)
            snapshot.placements.reserve(static_cast<size_t>(result.rows()));
            for (int i = 0; i < result.rows(); ++i) {
                GatherableSpawnPlacementRecord record;
                record.placement_id = result.unsigned_integer(i, 0);
                record.spawner_id = result.identifier(i, 1);
                record.rarity = static_cast<uint8_t>(result.integer(i, 2));
                record.def_id = result.identifier(i, 3);
                record.foliage_name = result.text(i, 4);
                record.foliage_number = static_cast<int32_t>(result.integer(i, 5));
                record.uuid_name = result.text(i, 6);
                record.uuid_number = static_cast<int32_t>(result.integer(i, 7));
                record.instance_key = static_cast<int32_t>(result.integer(i, 8));
                record.harvested = result.boolean(i, 9);
                if (!result.null(i, 10)) record.remove_at_epoch_s = GameClock::from_unix(result.real(i, 10));
                if (!result.null(i, 11)) record.replace_at_epoch_s = GameClock::from_unix(result.real(i, 11));
                snapshot.placements.push_back(std::move(record));
            }
        }
        return snapshot;
}

void GatherableSpawnStore::apply(const GatherableSpawnChanges& changes) {
        if (changes.added.empty() && changes.removed.empty() && changes.harvested.empty() && changes.rows.empty() &&
            changes.removed_rows.empty())
            return;
        auto session = database_.session();
        Transaction transaction(session);

        // One array parameter rather than one placeholder per id: a
        // world-wide `!rares reroll` can retire tens of thousands of
        // placements in one step, and an `= any($1::bigint[])` delete stays
        // one round trip regardless of how many.
        if (!changes.removed.empty()) {
            std::string ids = "{";
            for (size_t i = 0; i < changes.removed.size(); ++i) {
                if (i) ids += ',';
                ids += std::to_string(changes.removed[i]);
            }
            ids += '}';
            session.exec("delete from gatherable_spawns where placement_id = any($1::bigint[])", {ids});
        }

        // The rows of spawners this run no longer runs: two parallel arrays, one round trip, as the delete above.
        if (!changes.removed_rows.empty()) {
            std::string spawners = "{", rarities = "{";
            for (size_t i = 0; i < changes.removed_rows.size(); ++i) {
                if (i) { spawners += ','; rarities += ','; }
                spawners += std::to_string(changes.removed_rows[i].spawner_id);
                rarities += std::to_string(changes.removed_rows[i].rarity);
            }
            session.exec("delete from gatherable_spawn_rows r using unnest($1::numeric[], $2::smallint[]) as d(spawner_id, rarity)"
                         " where r.spawner_id = d.spawner_id and r.rarity = d.rarity",
                         {spawners + '}', rarities + '}'});
        }

        // Chunked multi-row INSERT (loot_pile_store.h's own shape), capped
        // well under libpq's 65535-parameter ceiling per statement: 5000
        // rows * 9 columns is 45000. A boot-sized save (~82000 placements,
        // docs/gathering-wire.md "Stage 2: the spawn worker") is then a
        // handful of round trips inside this one transaction, not one per
        // row. `harvested`/`remove_at`/`replace_at` are never set on a fresh
        // Add (their own column defaults -- false/null -- are exactly a
        // freshly-placed node's own state), so they are not columns here at
        // all.
        constexpr size_t kChunk = 5000;
        for (size_t start = 0; start < changes.added.size(); start += kChunk) {
            const size_t end = std::min(start + kChunk, changes.added.size());
            Parameters values;
            std::string rows_sql;
            auto push = [&values](const std::string& value) {
                values.push_back(value);
                return "$" + std::to_string(values.size());
            };
            for (size_t i = start; i < end; ++i) {
                const auto& p = changes.added[i];
                if (!rows_sql.empty()) rows_sql += ',';
                rows_sql += "(" + push(std::to_string(p.placement_id)) + "," + push(std::to_string(p.spawner_id)) +
                            "," + push(std::to_string(p.rarity)) + "," + push(std::to_string(p.def_id)) + "," +
                            push(p.foliage_name) + "," + push(std::to_string(p.foliage_number)) + "," +
                            push(p.uuid_name) + "," + push(std::to_string(p.uuid_number)) + "," +
                            push(std::to_string(p.instance_key)) + ")";
            }
            // A connection can drop after commit but before its acknowledgement.
            // Replaying that batch must accept its already-inserted placement ids.
            session.exec("insert into gatherable_spawns"
                         " (placement_id, spawner_id, rarity, def_id, foliage_name, foliage_number, uuid_name,"
                         "  uuid_number, instance_key)"
                         " values " + rows_sql + " on conflict (placement_id) do nothing", values);
        }

        // Never batched: a harvest report is one placement at a time in
        // real play (unlike a reroll's own mass Remove/Add), so this stays
        // the same per-row shape loot_pile_store.h's own set_item_quantity
        // already uses.
        for (const auto& h : changes.harvested)
            session.exec(
                "update gatherable_spawns set harvested = $2, remove_at = to_timestamp($3),"
                " replace_at = to_timestamp($4) where placement_id = $1",
                {std::to_string(h.placement_id), h.harvested ? "true" : "false",
                 h.remove_at_epoch_s ? std::optional<std::string>(std::to_string(GameClock::to_unix(*h.remove_at_epoch_s)))
                                     : std::nullopt,
                 h.replace_at_epoch_s ? std::optional<std::string>(std::to_string(GameClock::to_unix(*h.replace_at_epoch_s)))
                                      : std::nullopt});

        // At most one row per (spawner, rarity) -- 387 in the live world
        // (docs/gathering-wire.md "Stage 2: the spawn worker") -- so this
        // never needs the chunking the placements insert above does.
        if (!changes.rows.empty()) {
            Parameters values;
            std::string rows_sql;
            auto push = [&values](const std::string& value) {
                values.push_back(value);
                return "$" + std::to_string(values.size());
            };
            // A fill can be a few thousandths (Plant_GraveLily's x0.004): std::to_string's six decimals would round it.
            auto exact = [](double value) {
                char text[32];
                std::snprintf(text, sizeof text, "%.17g", value);
                return std::string(text);
            };
            // One row per (spawner, rarity) in one statement: Postgres refuses an upsert that touches a row twice
            // ("ON CONFLICT DO UPDATE command cannot affect row a second time"), which would fail the whole batch and
            // hold every later one behind it. The last record of a key wins, as two statements in order would.
            std::map<std::pair<uint64_t, uint8_t>, const GatherableSpawnRowRecord*> last;
            for (const auto& r : changes.rows) last[{r.spawner_id, r.rarity}] = &r;
            for (const auto& [key, row] : last) {
                const auto& r = *row;
                if (!rows_sql.empty()) rows_sql += ',';
                rows_sql += "(" + push(std::to_string(r.spawner_id)) + "," + push(std::to_string(r.rarity)) + "," +
                            push(std::to_string(r.quota)) + ",to_timestamp(" + push(std::to_string(GameClock::to_unix(r.due_at_epoch_s))) +
                            "),nullif(" + push(exact(r.fill)) + "::double precision,0))";
            }
            session.exec("insert into gatherable_spawn_rows (spawner_id, rarity, quota, due_at, fill) values " + rows_sql +
                         " on conflict (spawner_id, rarity) do update set"
                         " quota = excluded.quota, due_at = excluded.due_at, fill = excluded.fill",
                         values);
        }

        transaction.commit();
}

}  // namespace aoc::storage::pg
