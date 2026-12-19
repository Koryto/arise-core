// Holds the bodies moved out of monster_population.h.
// The header's own file comment explains the thing.
#include "world/monster_population.h"

#include "world/npc_display_name.h"
#include "world/chase_separation.h"
#include "features/live_rates/data/live_rates.h"

#include <cmath>
#include <fstream>
#include <unordered_map>
#include <random>
#include <set>
#include <stdexcept>
#include <utility>

namespace aoc::world {

MonsterPopulation MonsterPopulation::from_json(const nlohmann::json& doc, const MonsterCatalog& catalog,
                                               const std::set<std::string>& whole_slots) {
        const int schema = doc.at("schema_version").get<int>();
        if (schema != 1 && schema != 2) throw std::runtime_error("unsupported population schema");
        MonsterPopulation out;
        out.name = doc.at("name").get<std::string>();
        if (out.name.empty()) throw std::runtime_error("population name is empty");
        const auto number = [](const nlohmann::json& object, const char* field, double low, double high) {
            const auto& raw = object.at(field);
            if (!raw.is_number()) throw std::runtime_error(std::string(field) + " must be numeric");
            const double value = raw.get<double>();
            if (!std::isfinite(value) || value < low || value > high)
                throw std::runtime_error(std::string(field) + " outside supported range");
            return value;
        };
        const auto integer = [&](const nlohmann::json& object, const char* field, int low, int high) {
            if (!object.at(field).is_number_integer()) throw std::runtime_error(std::string(field) + " must be integer");
            return static_cast<int>(number(object, field, low, high));
        };
        out.visibility_radius_cm = number(doc, "visibility_radius_cm", 100, 100000);
        size_t max_alive = kLimit;
        uint32_t seed = 0;
        struct Region { bool enabled; size_t limit; };
        std::map<std::string, Region> regions;
        if (schema == 2) {
            max_alive = integer(doc, "max_alive", 1, static_cast<int>(kLimit));
            out.opens_per_tick = integer(doc, "opens_per_tick", 1, 64);
            out.tick_ms = integer(doc, "tick_ms", 50, 5000);
            seed = integer(doc, "selection_seed", 0, 2147483647);
            if (!doc.at("regions").is_object()) throw std::runtime_error("regions must be an object");
            for (const auto& [name, r] : doc.at("regions").items()) {
                if (name.empty() || !r.at("enabled").is_boolean()) throw std::runtime_error("invalid region");
                regions.emplace(name, Region{r.at("enabled").get<bool>(),
                    static_cast<size_t>(integer(r, "max_alive", 0, static_cast<int>(kLimit)))});
            }
        }
        std::mt19937 random(seed);
        const auto& entries = doc.at("monsters");
        // A bound on what is held in memory, not a count retail has: the
        // world's points are 76037 rows and its areas another 109288
        // candidates once expanded (below), 2026-10-04.
        constexpr size_t kRowLimit = 400000;
        if (!entries.is_array() || entries.empty() || entries.size() > kRowLimit)
            throw std::runtime_error("population must contain 1..400000 candidate rows");
        struct Candidate { NpcPlacement placement; double chance; std::string region; };
        std::map<std::string, std::vector<Candidate>> slots;
        std::vector<std::string> slot_order;
        std::set<std::string> ids, sources;
        size_t candidates = 0;
        const auto take = [&](const nlohmann::json& entry) {
            if (++candidates > kRowLimit) throw std::runtime_error("population exceeds 400000 candidate rows");
            std::string id = "<missing id>";
            try {
                NpcPlacement p;
                p.id = id = entry.at("id").get<std::string>();
                if (id.rfind("population:", 0) != 0 || id.size() <= 11 || id.size() > 128 || !ids.insert(id).second)
                    throw std::runtime_error("invalid/duplicate population id");
                const auto path = entry.at("class_path").get<std::string>();
                p.monster_definition = catalog.find(path);
                if (!p.monster_definition || p.monster_definition->class_path != path)
                    throw std::runtime_error("unsupported exact class_path: " + path);
                // A creature whose class hides its nameplate is named too, as
                // retail names it; the design data's "0" names no one
                // (world::is_name).
                if (auto name = entry.value("expected_name", std::string{}); is_name(name))
                    p.display_name = std::move(name);
                // A differing name is a rename, not a mix-up. One Blueprint
                // serves several named spawns -- Ancient_Lord is called
                // "Ancient Bane" and its three instances are Inibre, Reviex
                // and Jijurix -- and the population's name is the one the
                // client shows, so the emitter sends it. This was a hard
                // error while the Blueprint mapping was a hand-made guess;
                // it now comes from the client's own asset table
                // (design generator), so a disagreement no
                // longer means the class is wrong. It is still counted, so a
                // sudden jump is visible in the load line.
                if (!p.display_name.empty() && p.display_name != p.monster_definition->display_name) ++out.renamed;
                if (p.display_name.size() > 96) throw std::runtime_error("population name too long");
                p.archetype = p.monster_definition->archetype;
                p.body_radius_cm = p.monster_definition->body_radius_cm;
                const int low = integer(entry, schema == 1 ? "level" : "level_min", 1, 51);
                const int high = schema == 1 ? low : integer(entry, "level_max", low, 51);
                p.level = low + static_cast<int>(random() % static_cast<uint32_t>(high - low + 1));
                p.level_base = p.level;
                p.elite_rank = integer(entry, "elite_rank", 0, 5);
                for (int level = low; level <= high; ++level)
                    if (p.elite_rank != p.monster_definition->elite_rank_at(level))
                        throw std::runtime_error("source rank differs from Blueprint defaults");
                // A week, not a day. Tumok the Wretched comes back after 71
                // to 73 hours, which is what makes him a world boss; a day
                // was the bound until his population was imported.
                constexpr int64_t kRespawnMax = 7 * 86400;
                p.boss = entry.value("boss", false);
                p.respawn_seconds_min = integer(entry, schema == 1 ? "respawn_seconds" : "respawn_seconds_min", 0, kRespawnMax);
                p.respawn_seconds_max = schema == 1 ? p.respawn_seconds_min :
                    integer(entry, "respawn_seconds_max", p.respawn_seconds_min, kRespawnMax);
                p.respawn_seconds = p.respawn_seconds_max;
                p.health = 0; // computed from design data before registration
                p.x_cm = number(entry, "x_cm", -1e8, 1e8);
                p.y_cm = number(entry, "y_cm", -1e8, 1e8);
                p.z_cm = number(entry, "z_cm", -1e8, 1e8);
                p.yaw_deg = number(entry, "yaw_deg", -360, 360);
                const auto& source = entry.at("source");
                const auto group = source.at("group").get<std::string>();
                const auto guid = source.at("population_guid").get<std::string>();
                const auto& index = source.at("instance_index");
                if (group.empty() || guid.empty() || guid.find_first_not_of("0123456789") != std::string::npos ||
                    !index.is_number_integer() || index.get<int64_t>() < 0)
                    throw std::runtime_error("invalid source group/GUID/index");
                // The spawn record a commission's target sets place (C5).
                p.spawn_record = [&guid]() -> uint64_t {
                    try { return std::stoull(guid); } catch (const std::exception&) { return 0; }
                }();
                // A node-layout row's owning settlement. Only a dynamically
                // levelled row uses it: the curve is read at that node's level.
                // layout_node is a hex guid (0x...), unlike population_guid.
                if (source.value("dynamic_level", false) && source.contains("layout_node") &&
                    !source.at("layout_node").is_null()) {
                    const auto node = source.at("layout_node").get<std::string>();
                    try {
                        p.dynamic_node = static_cast<int64_t>(std::stoll(node, nullptr, 0));
                    } catch (const std::exception&) {
                        throw std::runtime_error("bad layout_node '" + node + "'");
                    }
                } else if (source.value("dynamic_level", false) && !source.contains("dynamic_level_shift")) {
                    // On no layout: the node is the ZOI's at its point, found where the curve is read (#1837).
                    p.dynamic_by_zone = true;
                }
                // A wilderness record names no single place but a list of
                // them, and each place is its own instance. Without the point
                // in the key they all collapse into one and the file is
                // refused as duplicated. Absent for an ordinary single-point
                // record, whose key is exactly what it was.
                std::string point;
                if (source.contains("area_point")) {
                    const auto& area = source.at("area_point");
                    if (!area.is_number_integer() || area.get<int64_t>() < 0)
                        throw std::runtime_error("invalid source area point");
                    point = ":" + area.dump();
                }
                if (!sources.insert(group + ":" + index.dump() + point).second)
                    throw std::runtime_error("duplicate source instance");
                // Optional: schema 1 predates it, and a roster entry has none.
                if (source.contains("asset_guid")) {
                    const auto asset = source.at("asset_guid").get<std::string>();
                    if (!asset.empty() && asset.find_first_not_of("0123456789") == std::string::npos)
                        p.definition_guid = std::stoull(asset);
                }
                const auto region = schema == 1 ? group : entry.at("region").get<std::string>();
                if (schema == 2 && (!regions.count(region) || region != group))
                    throw std::runtime_error("missing/mismatched region configuration");
                const auto slot = schema == 1 ? id : entry.at("spawn_slot").get<std::string>();
                if (slot.empty() || slot.size() > 128) throw std::runtime_error("invalid spawn slot");
                p.spawn_slot = slot;
                const double chance = schema == 1 ? 100 : number(entry, "chance_percent", 0.000001, 100);
                // The hours of the day it stands, where its set's filter
                // names them (FPopulationFilters TimeOfDayStart/End): a night
                // pack 20..5, a day pack 5..20. Optional.
                if (entry.contains("active_hours")) {
                    const auto& hours = entry.at("active_hours");
                    if (!hours.is_array() || hours.size() != 2 || !hours[0].is_number_integer() ||
                        !hours[1].is_number_integer())
                        throw std::runtime_error("active_hours must be [start, end]");
                    const int start = hours[0].get<int>(), end = hours[1].get<int>();
                    if (start < 0 || start > 24 || end < 0 || end > 24 || start == end)
                        throw std::runtime_error("active_hours outside 0..24");
                    out.active_hours[p.id] = {start, end};
                }
                if (!slots.count(slot)) slot_order.push_back(slot);
                auto& choices = slots[slot];
                if (!choices.empty()) {
                    // The same place on the flat. Not the same height: each
                    // alternative stands its own capsule on the one floor
                    // (tools/population_placement.py), so a goblin's middle
                    // is 48 cm above a wolf's at the same point.
                    const auto& first = choices.front();
                    if (first.region != region || first.placement.x_cm != p.x_cm ||
                        first.placement.y_cm != p.y_cm || std::abs(first.placement.z_cm - p.z_cm) > 2000)
                        throw std::runtime_error("spawn alternatives must share region and position");
                }
                choices.push_back({std::move(p), chance, region});
            } catch (const std::exception& error) {
                throw std::runtime_error(id + ": " + error.what());
            }
        };
        for (const auto& entry : entries) take(entry);
        // An area's creatures (tools/import_population.py, world.json "areas"):
        // MinNumSpawns..MaxNumSpawns points scattered over the area's circles,
        // each a slot whose alternatives are the area's species. Written once
        // per area -- the species, then [k, x, y, floor, yaw, slot, circle]
        // per point -- and made into the rows `take` reads here, each standing
        // its own standing height over the point's floor.
        if (doc.contains("areas")) {
            const auto& areas = doc.at("areas");
            if (!areas.is_array()) throw std::runtime_error("areas must be an array");
            for (const auto& area : areas) {
                const auto group_guid = area.at("group_guid").get<std::string>();
                const auto& species = area.at("species");
                const auto& points = area.at("slots");
                if (!species.is_array() || species.empty() || !points.is_array())
                    throw std::runtime_error("area " + group_guid + ": species and slots must be arrays");
                for (const auto& point : points) {
                    if (!point.is_array() || point.size() < 6 || !point[0].is_number_integer() ||
                        point[0].get<int64_t>() < 0 || !point[3].is_number() || !point[5].is_string())
                        throw std::runtime_error("area " + group_guid + ": slot must be [k, x, y, floor, yaw, slot, ...]");
                    const auto k = point[0].get<int64_t>();
                    for (const auto& templ : species) {
                        nlohmann::json row = templ;
                        const auto definition = catalog.find(row.at("class_path").get<std::string>());
                        const double standing = definition ? definition->standing_height_cm : kPlayerStandingHeightCm;
                        row["id"] = "population:" + group_guid + ":" +
                                    std::to_string(row.at("source").at("instance_index").get<int64_t>()) + ":" +
                                    std::to_string(k);
                        row["spawn_slot"] = point[5];
                        row["x_cm"] = point[1];
                        row["y_cm"] = point[2];
                        row["z_cm"] = point[3].get<double>() + standing;
                        row["yaw_deg"] = point[4];
                        row["source"]["area_point"] = k;
                        if (area.contains("active_hours")) row["active_hours"] = area.at("active_hours");
                        take(row);
                    }
                }
            }
        }
        for (const auto& slot : slot_order) {
            auto& choices = slots.at(slot);
            double total = 0;
            for (const auto& choice : choices) total += choice.chance;
            if (total > 0 && total < 100 && whole_slots.count(slot)) {
                for (auto& choice : choices) choice.chance *= 100.0 / total;
                total = 100;
                ++out.slots_made_whole;
            }
            // Under 100 is not incomplete, it is a point that stands empty
            // part of the time: 387 slots in live regions cover 50, 33.3,
            // 66.7 or 85.7 percent between their alternatives, and refusing
            // them made those points empty always -- further from the source
            // than occupied sometimes. Over 100 is still wrong, because then
            // the alternatives are over-subscribed and one of them can never
            // come up.
            if (total > 100.05) throw std::runtime_error(slot + ": over-subscribed probability set");
            const auto& region = choices.front().region;
            if (schema == 2 && (!regions.at(region).enabled ||
                (regions.at(region).limit && out.region_counts[region] >= regions.at(region).limit))) continue;
            if (out.placements.size() >= max_alive)
                throw std::runtime_error("selected population exceeds max_alive; increase it or cap/disable regions");
            // Fixed arithmetic makes startup choices reproducible across
            // platforms. Rolled over a hundred rather than over the total, so
            // a slot whose alternatives cover only half of it is occupied
            // half the time and empty the rest.
            //
            // Whether the point is occupied is decided once, at load: it is
            // occupied for this run of the server or it is not. What stands
            // there is drawn again at each respawn
            // (GameServer::draw_population_placement), within the kind this
            // roll gave the slot (`respawn_alternative`). What retail does at
            // a respawn is not known: no capture shows a point's creature come
            // back (docs/monster-population.md, "A slot keeps its kind").
            std::vector<double> chances;
            std::vector<bool> hunting;
            for (const auto& choice : choices) {
                chances.push_back(choice.chance);
                hunting.push_back(huntable(choice.placement));
            }
            chances = hunt_share_chances(std::move(chances), hunting,
                                         live_rates::factor(live_rates::Rate::HuntShare));
            const double roll = (static_cast<double>(random()) / 4294967296.0) * 100.0;
            const size_t selected = draw_alternative(chances, roll);
            if (selected == kNoAlternative) continue;
            if (choices.size() > 1) {
                out.rolls[slot] = roll;
                auto& kept = out.alternatives[slot];
                kept.reserve(choices.size());
                for (auto& choice : choices) {
                    choice.placement.region = region;
                    kept.push_back({choice.placement, choice.chance});
                }
            }
            choices[selected].placement.region = region;
            out.placements.push_back(std::move(choices[selected].placement));
            ++out.region_counts[region];
        }
        return out;
}

void MonsterPopulation::mark_world_bosses() {
    for (auto& placement : placements) {
        placement.world_boss = placement.boss;
        placement.world_boss_tuned = placement.boss;
    }
    for (auto& [slot, choices] : alternatives)
        for (auto& choice : choices) {
            choice.placement.world_boss = choice.placement.boss;
            choice.placement.world_boss_tuned = choice.placement.boss;
        }
}

MonsterPopulation MonsterPopulation::load(const std::filesystem::path& path, const MonsterCatalog& catalog,
                                          const std::set<std::string>& whole_slots) {
        // A guard against a file that cannot be held, not a network limit.
        // The whole world's non-conditional content is 36375 slots and 37 MB,
        // which loads; the cap was 32 MiB back when the population could not
        // exceed the channel range anyway.
        if (std::filesystem::file_size(path) > 128 * 1024 * 1024)
            throw std::runtime_error("population configuration exceeds 128 MiB");
        std::ifstream input(path);
        if (!input) throw std::runtime_error("cannot read population " + path.string());
        return from_json(nlohmann::json::parse(input), catalog, whole_slots);
}

bool draw_keeps_creature(const NpcPlacement& current, const NpcPlacement& drawn) {
    return drawn.monster_definition == current.monster_definition && drawn.rare_spawn == current.rare_spawn;
}

bool huntable(const NpcPlacement& placement) {
    return placement.archetype.rfind("Hunting_", 0) == 0;
}

std::vector<double> hunt_share_chances(std::vector<double> chances, const std::vector<bool>& hunting,
                                       double hunt_share) {
    double hunted = 0, other = 0;
    for (size_t i = 0; i < chances.size(); ++i) (hunting[i] ? hunted : other) += chances[i];
    if (hunted <= 0 || other <= 0 || !(hunt_share < 1)) return chances;
    const double share = std::max(0.0, hunt_share);
    const double freed = hunted * (1 - share);
    for (size_t i = 0; i < chances.size(); ++i)
        chances[i] = hunting[i] ? chances[i] * share : chances[i] + freed * chances[i] / other;
    return chances;
}

size_t draw_alternative(const std::vector<double>& chances, double roll) {
    double total = 0;
    for (const double chance : chances) total += chance;
    if (!(roll < total)) return kNoAlternative;
    size_t last = kNoAlternative;
    for (size_t i = 0; i < chances.size(); ++i) {
        if (chances[i] <= 0) continue;
        last = i;
        if (roll < chances[i]) return i;
        roll -= chances[i];
    }
    return last;   // the rounding of the walk, not the empty part: the last that can stand, as the load always took
}

size_t respawn_alternative(const std::vector<double>& chances, const std::vector<bool>& hunting, double slot_roll,
                           double fresh, bool keep_kind) {
    const size_t kind = keep_kind && slot_roll >= 0 ? draw_alternative(chances, slot_roll) : kNoAlternative;
    if (kind == kNoAlternative) return draw_alternative(chances, fresh);
    auto of_kind = chances;
    double total = 0;
    for (size_t i = 0; i < of_kind.size(); ++i) {
        if (hunting[i] != hunting[kind]) of_kind[i] = 0;
        total += of_kind[i];
    }
    return draw_alternative(of_kind, fresh / 100.0 * total);
}

PopulationSpacing space_population(MonsterPopulation& population, double spacing_cm, const SpawnSpot& spot) {
    PopulationSpacing out;
    if (!(spacing_cm > 0)) return out;
    // Every point placed so far, in cells a spacing wide: the points round a new one are in the 5 x 5 cells about it
    // (the ring it may move onto reaches twice the spacing out).
    std::unordered_map<uint64_t, std::vector<const NpcPlacement*>> cells;
    const auto cell_of = [&](double x, double y) {
        const auto cx = static_cast<int64_t>(std::floor(x / spacing_cm)), cy = static_cast<int64_t>(std::floor(y / spacing_cm));
        return std::pair{cx, cy};
    };
    const auto key = [](int64_t cx, int64_t cy) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
    };
    const auto file = [&](const NpcPlacement& placement) {
        const auto [cx, cy] = cell_of(placement.x_cm, placement.y_cm);
        cells[key(cx, cy)].push_back(&placement);
    };
    const auto round = [&](const NpcPlacement& placement) {
        std::vector<ChaseSpot> others;
        const auto [cx, cy] = cell_of(placement.x_cm, placement.y_cm);
        for (int64_t dx = -2; dx <= 2; ++dx)
            for (int64_t dy = -2; dy <= 2; ++dy)
                if (const auto found = cells.find(key(cx + dx, cy + dy)); found != cells.end())
                    for (const auto* other : found->second)
                        if (std::abs(other->z_cm - placement.z_cm) < kSpacingStoreyCm)
                            others.push_back({other->x_cm, other->y_cm, spacing_cm / 2});
        return others;
    };
    const auto fixed = [](const NpcPlacement& placement) {
        return placement.interact_info.exact_location_spawn || placement.interactable || placement.platform_ground ||
               placement.boss || placement.spawn_slot.empty();
    };
    for (const auto& placement : population.placements)
        if (fixed(placement)) file(placement);
    for (auto& placement : population.placements) {
        if (fixed(placement)) continue;
        auto others = round(placement);
        const ChaseSpot here{placement.x_cm, placement.y_cm, spacing_cm / 2};
        const auto crowding = std::min_element(others.begin(), others.end(), [&](const ChaseSpot& a, const ChaseSpot& b) {
            return std::hypot(a.x - here.x, a.y - here.y) < std::hypot(b.x - here.x, b.y - here.y);
        });
        if (crowding == others.end() || std::hypot(crowding->x - here.x, crowding->y - here.y) >= spacing_cm) {
            file(placement);
            continue;
        }
        ++out.crowded;
        // The first spot of the ring round its own point, `spacing_cm` out, starting straight away from the nearest
        // (or east, standing on it), that is clear of all of them (`separated_chase_stop`) and has its floor; a spot
        // whose floor is another's goes into `others`, so the next turn of the ring passes it.
        const double away = std::atan2(here.y - crowding->y, here.x - crowding->x);
        const auto own = spot(placement);
        bool moved = false;
        for (int attempt = 0; own && attempt < 2 * kChaseSeparationStepsPerSide && !moved; ++attempt) {
            const ChaseSpot start{here.x + spacing_cm * std::cos(away), here.y + spacing_cm * std::sin(away),
                                  spacing_cm / 2};
            const auto ring = separated_chase_stop(here.x, here.y, start, others);
            const bool clear = std::all_of(others.begin(), others.end(), [&](const ChaseSpot& other) {
                return std::hypot(ring.x - other.x, ring.y - other.y) >= spacing_cm - 1e-6;
            });
            if (!clear) break;
            auto there = placement;
            there.x_cm = ring.x;
            there.y_cm = ring.y;
            const auto stands = spot(there);
            if (!stands || std::abs((*stands)[2] - (*own)[2]) > kSpacingClimbCm ||
                std::hypot((*stands)[0] - ring.x, (*stands)[1] - ring.y) > spacing_cm / 4) {
                others.push_back({ring.x, ring.y, spacing_cm / 2});
                continue;
            }
            const double dz = (*stands)[2] - (*own)[2];
            const auto shift = [&](NpcPlacement& p) {
                p.x_cm = ring.x;
                p.y_cm = ring.y;
                p.z_cm += dz;
            };
            if (const auto slot = population.alternatives.find(placement.spawn_slot); slot != population.alternatives.end())
                for (auto& choice : slot->second) shift(choice.placement);
            shift(placement);
            moved = true;
        }
        ++(moved ? out.moved : out.kept);
        file(placement);
    }
    return out;
}

}  // namespace aoc::world
