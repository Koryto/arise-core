// Migration 232 (storage/postgres/schema.h): the stored times move onto the synchronized clock of the new epoch by
// exactly GameClock::kEpoch - GameClock::kPreviousEpoch, and it reaches every table written on that clock. No database:
// the migration's text against world/game_clock.h, so a later change of either that leaves the two apart fails here.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "storage/postgres/schema.h"
#include "world/game_clock.h"

#include <cassert>
#include <cctype>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using aoc::storage::pg::core_migrations;
using aoc::world::GameClock;

namespace {

const aoc::storage::pg::Migration* core_migration(int version) {
    for (const auto& migration : core_migrations())
        if (migration.version == version) return &migration;
    return nullptr;
}

/// Every whole number that follows " - " in `sql`: the shifts the migration subtracts.
std::vector<int64_t> subtracted(std::string_view sql) {
    std::vector<int64_t> out;
    for (size_t at = sql.find(" - "); at != std::string_view::npos; at = sql.find(" - ", at + 3)) {
        size_t digit = at + 3;
        if (digit >= sql.size() || !std::isdigit(static_cast<unsigned char>(sql[digit]))) continue;
        int64_t value = 0;
        while (digit < sql.size() && std::isdigit(static_cast<unsigned char>(sql[digit])))
            value = value * 10 + (sql[digit++] - '0');
        out.push_back(value);
    }
    return out;
}

}  // namespace

int main() {
    // The previous epoch is the one migrations 19 and 46 moved the Unix times by.
    const std::string previous = std::to_string(GameClock::kPreviousEpoch);
    for (const int version : {19, 46}) {
        const auto* migration = core_migration(version);
        assert(migration && std::string_view(migration->statements).find("- " + previous) != std::string_view::npos);
    }

    const auto* migration = core_migration(232);
    assert(migration);
    const std::string_view sql = migration->statements;

    // Every shift is the change of epoch, and there is one per moved time.
    const auto shifts = subtracted(sql);
    assert(shifts.size() == 25);
    for (const auto shift : shifts) assert(shift == GameClock::kEpoch - GameClock::kPreviousEpoch);

    // Every time is moved by GameClock::from_previous_epoch's rule: only above 0, and held at 1.
    assert(sql.find("- 7500000)") == std::string_view::npos);   // never a bare subtraction
    size_t clamped = 0;
    for (size_t at = sql.find(" - 7500000, 1)"); at != std::string_view::npos; at = sql.find(" - 7500000, 1)", at + 1)) ++clamped;
    assert(clamped == shifts.size());

    // Every table written on the synchronized clock (the audit in the migration's comment).
    for (const char* column : {
             "node.node_plots set building_phase_end", "node.node_plots set expansion_phase_end",
             "node.node_mayor_commission_hands set refilled_at", "node.node_mayor_commissions set \"time\"",
             "craft.processing_jobs set effective_start", "craft.character_processing_jobs set start_time",
             "quest.character_quests set accepted_at", "quest.character_quests set completed_at",
             "quest.character_quests set next_started_at", "quest.character_story_quests set started_at",
             "quest.character_story_quests set completed_at", "quest.character_destinies set started_at",
             "set milestone_at = array(", "quest.character_destiny_tasks set completed_at",
             "item.stabled_ships set created_at", "item.stabled_ships set updated_at", "item.stabled_ships set sunk_at",
             "player.character_home set respawn_used_at", "world.gatherable_spawn_rows set due_at",
             "world.gatherable_spawns set remove_at", "world.gatherable_spawns set replace_at",
             "player.stabled_vehicles set deploy_due_at", "node.freehold_plants set planted_at"})
        assert(sql.find(column) != std::string_view::npos);
    // Both shapes of a story quest's objectives (migration 46).
    assert(sql.find("q.objectives->'objectives'") != std::string_view::npos &&
           sql.find("from jsonb_array_elements(q.objectives) with ordinality") != std::string_view::npos);
    std::cout << "test_game_clock_epoch_migration: ok\n";
}
