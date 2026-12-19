#pragma once
#include "world/monster_catalog.h"
#include "world/npc.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <random>

namespace aoc::world {

// Validate all candidates before selecting one alternative per source slot.
// Limits count occupied slots (including corpses waiting to respawn).
struct MonsterPopulation {
    // What one CONNECTION can hold at once is the reserved channel range; the
    // world is not bounded by it any more, because a channel is taken when a
    // monster is opened to a player and given back when it is let go. This is
    // the loader's own guard against a configuration that cannot be held in
    // memory, not a network limit.
    static constexpr size_t kLimit = 250000;
    /// The close radius over the open radius. Wider on purpose: on a single
    /// boundary a player standing still would open and close the same actor
    /// every tick. The Embersprings keep the same band (world/embersprings.h).
    static constexpr double kCloseRadiusScale = 1.25;
    std::string name;
    double visibility_radius_cm = 0;
    int opens_per_tick = 1, tick_ms = 500;
    std::map<std::string, size_t> region_counts;
    std::vector<NpcPlacement> placements;
    /// How many placements the population renamed away from their Blueprint.
    size_t renamed = 0;
    /// What else could have stood at a slot, kept so a respawn can draw
    /// again. A Grim Harvester sits at eight percent on 216 skeleton points;
    /// drawing once at load made every one of them a Grim Harvester for the
    /// life of the server, where the source means it to be roughly one spawn
    /// in twelve. Only slots with a real choice are kept.
    struct Alternative { NpcPlacement placement; double chance; };
    std::map<std::string, std::vector<Alternative>> alternatives;
    /// The roll in [0, 100) the load drew each slot of `alternatives` with: what keeps a slot's kind, huntable or
    /// not, across its respawns (`respawn_alternative`).
    std::map<std::string, double> rolls;
    /// How many slots `whole_slots` scaled up to a whole hundred.
    size_t slots_made_whole = 0;
    /// The game hours a placement stands, [start, end) wrapping past midnight
    /// when start > end, by placement id: its set's FPopulationFilters
    /// TimeOfDayStart/End (world.json `active_hours`; tools/population_cachedb.py).
    /// A placement not named here stands at every hour.
    std::map<std::string, std::pair<int, int>> active_hours;

    /// `whole_slots`: slots whose alternatives are scaled to add up to a
    /// hundred, so one of them always stands -- the starting areas' people
    /// whose sets the importer halved (design/starter-npcs.json whole_slots,
    /// docs/starter-quests.md). The draw is the same draw; only where it
    /// lands changes, so every other slot stands as it would. Each source
    /// record also gives its placement the spawn record a commission's
    /// target sets place (NpcPlacement::spawn_record, docs/crafting.md C5).
    static MonsterPopulation from_json(const nlohmann::json& doc, const MonsterCatalog& catalog,
                                       const std::set<std::string>& whole_slots = {});

    static MonsterPopulation load(const std::filesystem::path& path, const MonsterCatalog& catalog,
                                  const std::set<std::string>& whole_slots = {});

    /// Another file's placements beside these, as one population: its
    /// regions, slots and alternatives join, and this one's own settings --
    /// name, radius, pace -- stay. The traders arrive this way
    /// (config/monsters/populations/trading.json after world.json,
    /// docs/trading.md section 2), because world.json is written whole by
    /// tools/import_population.py and rows added to it by hand would go with
    /// the next import. An id or a spawn slot both files carry is refused,
    /// as a duplicate within one file is: which of the two the world would
    /// stand up is not something to leave to the order of the files.
    void merge(MonsterPopulation&& extra) {
        std::set<std::string> ids, slots;
        for (const auto& placement : placements) {
            ids.insert(placement.id);
            slots.insert(placement.spawn_slot);
        }
        for (const auto& [slot, choices] : alternatives) {
            slots.insert(slot);
            for (const auto& choice : choices) ids.insert(choice.placement.id);
        }
        // A placement drawn at a slot with alternatives is in both of the
        // other population's lists; each id and slot counts once.
        std::set<std::string> extra_ids, extra_slots;
        for (const auto& placement : extra.placements) {
            extra_ids.insert(placement.id);
            extra_slots.insert(placement.spawn_slot);
        }
        for (const auto& [slot, choices] : extra.alternatives) {
            extra_slots.insert(slot);
            for (const auto& choice : choices) extra_ids.insert(choice.placement.id);
        }
        for (const auto& id : extra_ids)
            if (ids.count(id)) throw std::runtime_error(id + ": in both populations");
        for (const auto& slot : extra_slots)
            if (slots.count(slot)) throw std::runtime_error(slot + ": a spawn slot in both populations");
        if (placements.size() + extra.placements.size() > kLimit)
            throw std::runtime_error("merged population exceeds the loader's limit");
        for (auto& placement : extra.placements) placements.push_back(std::move(placement));
        for (const auto& [region, count] : extra.region_counts) region_counts[region] += count;
        for (auto& [slot, choices] : extra.alternatives) alternatives.emplace(slot, std::move(choices));
        rolls.insert(extra.rolls.begin(), extra.rolls.end());
        for (auto& [id, hours] : extra.active_hours) active_hours.emplace(id, hours);
        renamed += extra.renamed;
    }

    /// Marks every `boss` row, and every alternative of one, as a world boss (`NpcPlacement::world_boss`). For
    /// world-bosses.json before the merge, so world.json's own boss rows (giants, ancient lords) stay unmarked.
    void mark_world_bosses();

    /// `extra`'s rows whose id or spawn slot this population already holds,
    /// taken out of `extra` -- each with its slot's alternatives, its region
    /// count and its hours -- and returned by id, so the rest can `merge`.
    /// For a file of rows put beside world.json by hand that a later import
    /// may place too (world-bosses.json's Bloodmage Triune, Round 18 bug 11,
    /// whose class the import refuses today): world.json's row stands, and
    /// the file's others -- Tumok the Wretched -- still join, where `merge`
    /// alone refuses the whole file. Nothing changes when nothing clashes.
    std::vector<std::string> take_out_clashes(MonsterPopulation& extra) const {
        std::set<std::string> ids, slots;
        for (const auto& placement : placements) {
            ids.insert(placement.id);
            slots.insert(placement.spawn_slot);
        }
        for (const auto& [slot, choices] : alternatives) {
            slots.insert(slot);
            for (const auto& choice : choices) ids.insert(choice.placement.id);
        }
        std::set<std::string> clashing;
        for (const auto& placement : extra.placements)
            if (ids.count(placement.id) || slots.count(placement.spawn_slot)) clashing.insert(placement.spawn_slot);
        for (const auto& [slot, choices] : extra.alternatives) {
            if (slots.count(slot)) clashing.insert(slot);
            for (const auto& choice : choices)
                if (ids.count(choice.placement.id)) clashing.insert(slot);
        }
        std::vector<std::string> taken;
        if (clashing.empty()) return taken;
        std::vector<NpcPlacement> kept;
        for (auto& placement : extra.placements) {
            if (!clashing.count(placement.spawn_slot)) {
                kept.push_back(std::move(placement));
                continue;
            }
            taken.push_back(placement.id);
            extra.active_hours.erase(placement.id);
            if (const auto counted = extra.region_counts.find(placement.region);
                counted != extra.region_counts.end() && counted->second && --counted->second == 0)
                extra.region_counts.erase(counted);
        }
        extra.placements = std::move(kept);
        for (const auto& slot : clashing) {
            const auto found = extra.alternatives.find(slot);
            if (found == extra.alternatives.end()) continue;
            for (const auto& choice : found->second) extra.active_hours.erase(choice.placement.id);
            extra.alternatives.erase(found);
            extra.rolls.erase(slot);
        }
        return taken;
    }
};

/// Whether a respawn's draw lands on the creature already standing at its
/// slot: the same class (the one MonsterDefinition) and the same rare-spawn
/// tag. Alternatives of one class can differ in the tag their spawn records
/// give them (NpcPlacement::rare_spawn), which changes what the kill pays, so
/// a draw between a tagged and an untagged one is a change, not a keep
/// (docs/monster-population.md, "The rare-spawn tag").
bool draw_keeps_creature(const NpcPlacement& current, const NpcPlacement& drawn);

/// Whether `placement` is a huntable: a Hunting_* Blueprint, which only a harvest takes down
/// (`GameServer::stamp_hunting_ids` asks the same).
bool huntable(const NpcPlacement& placement);

/// The chances a slot's draw goes by (docs/monster-population.md, "Fewer huntables"): `chances` as the population gives
/// them, except in a slot with a huntable (`hunting`) and another alternative both, where each huntable's is
/// multiplied by `hunt_share` (the live rate, 0..1) and what they give up goes to the others in proportion to theirs.
/// The total stays, so the part of the slot that stands empty does too. A slot of huntables only, or of none, is
/// returned as it is.
std::vector<double> hunt_share_chances(std::vector<double> chances, const std::vector<bool>& hunting,
                                       double hunt_share);

/// What `draw_alternative` and `respawn_alternative` give for a roll in the part of a slot that stands empty.
inline constexpr size_t kNoAlternative = static_cast<size_t>(-1);

/// The alternative a roll in [0, 100) lands on, walking `chances` in order; kNoAlternative when it falls past their
/// total, the part of the slot that stands empty.
size_t draw_alternative(const std::vector<double>& chances, double roll);

/// The alternative a respawn stands at a slot, `fresh` a new roll in [0, 100). `keep_kind` (creature-ai.json
/// respawn.redraw_kind off): the kind -- huntable or not -- is the one the slot's load roll `slot_roll` lands on under
/// `chances` now, and `fresh` picks among that kind's alternatives by their chances. A slot's kind then never depends
/// on what was killed or harvested there, so the share of huntables stays the chances' (docs/monster-population.md,
/// "A slot keeps its kind"). Off, or no load roll (`slot_roll` < 0): `fresh` over all of them, kNoAlternative past their
/// total.
size_t respawn_alternative(const std::vector<double>& chances, const std::vector<bool>& hunting, double slot_roll,
                           double fresh, bool keep_kind);

/// Where a placement can stand at a point: its middle, on the floor it would be put on there; nothing where the
/// caller's ground has no floor for it.
using SpawnSpot = std::function<std::optional<std::array<double, 3>>(const NpcPlacement&)>;

/// What `space_population` did: points it found closer than the spacing to one placed before them, how many of those
/// it moved and how many it kept where they were (no clear spot on their own floor).
struct PopulationSpacing { size_t crowded = 0, moved = 0, kept = 0; };

/// Moves each population point that stands within `spacing_cm` of another on its floor to a spot round its own point
/// that does not (docs/monster-population.md, "Spacing"), so no two creatures stand on top of each other. Placed in
/// order: what never moves first (an ExactLocation spawn, an interactable, a node town's own ground, a boss), then
/// the others, each against those placed before it. A moved point stands on `spot`'s floor, within
/// `kSpacingClimbCm` of its own height, and its slot's alternatives move with it, so every respawn stands there too.
/// 0 spacing: nothing moves.
PopulationSpacing space_population(MonsterPopulation& population, double spacing_cm, const SpawnSpot& spot);

/// The most a spaced point's floor may lie above or below its own: a slope's rise over a few metres, under a storey.
inline constexpr double kSpacingClimbCm = 150;
/// Two points further apart in height than this are on different floors (a cave under a hill, a tower's top) and
/// never crowd each other.
inline constexpr double kSpacingStoreyCm = 300;

} // namespace aoc::world
