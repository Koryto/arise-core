#include "features/dynamic_events/harbinger/harbinger_rules.h"

#include "features/dynamic_events/runtime/world_quest.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <mutex>
#include <numbers>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events::harbinger {

namespace {

struct RulesTable {
    std::array<CoreObjective, 10> core{};
    std::array<uint64_t, 6> phases{};
    std::array<Region, 3> regions{};
    std::array<Wave, 3> waves{};
    std::array<Commander, 3> commanders{};
    std::array<Lobby, 9> lobbies{};
    std::array<Chest, 9> chests{};
    bool loaded = false;
};

std::mutex g_rules_mu;
RulesTable g_rules;

uint64_t parse_u64(const nlohmann::json& v) {
    if (v.is_number_unsigned()) return v.get<uint64_t>();
    return std::stoull(v.get<std::string>(), nullptr, 0);
}

Vec3 parse_vec3(const nlohmann::json& v) {
    return Vec3{v.at(0).get<double>(), v.at(1).get<double>(), v.at(2).get<double>()};
}

std::filesystem::path find_rules_file() {
    std::error_code ec;
    for (const auto& candidate : {
             std::filesystem::path("design/harbinger-rules.json"),
             std::filesystem::path("../design/harbinger-rules.json"),
             std::filesystem::path("../../design/harbinger-rules.json"),
             std::filesystem::path("../../../design/harbinger-rules.json"),
         }) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

void parse_rules_into(const std::filesystem::path& path, RulesTable& out) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path.string());
    const auto doc = nlohmann::json::parse(in);

    const auto& core = doc.at("core_objectives");
    if (core.size() != out.core.size()) throw std::runtime_error("harbinger-rules.json: expected 10 core_objectives");
    for (size_t i = 0; i < out.core.size(); ++i) {
        out.core[i] = {core[i].at("stage").get<int>(), parse_u64(core[i].at("id")), core[i].at("name").get<std::string>()};
    }

    const auto& phases = doc.at("phase_objectives");
    if (phases.size() != out.phases.size()) throw std::runtime_error("harbinger-rules.json: expected 6 phase_objectives");
    for (size_t i = 0; i < out.phases.size(); ++i) out.phases[i] = parse_u64(phases[i]);

    const auto& regions = doc.at("regions");
    if (regions.size() != out.regions.size()) throw std::runtime_error("harbinger-rules.json: expected 3 regions");
    for (size_t i = 0; i < out.regions.size(); ++i) {
        const auto& r = regions[i];
        out.regions[i] = {r.at("code").get<std::string>(), r.at("word").get<std::string>(),
                          r.at("long_word").get<std::string>(), r.at("name").get<std::string>(),
                          parse_u64(r.at("location")), parse_u64(r.at("gate_socket")),
                          parse_vec3(r.at("gate")), r.at("goto_bearing_deg").get<double>()};
    }

    const auto& waves = doc.at("waves");
    if (waves.size() != out.waves.size()) throw std::runtime_error("harbinger-rules.json: expected 3 waves");
    for (size_t i = 0; i < out.waves.size(); ++i) {
        const auto& w = waves[i];
        out.waves[i] = {w.at("name").get<std::string>(), parse_u64(w.at("timer")), parse_u64(w.at("wave")),
                        parse_u64(w.at("set")), w.at("timer_s").get<double>(), w.at("kills").get<uint32_t>(),
                        w.at("entries").get<uint32_t>(), w.at("counted").get<uint32_t>()};
    }

    const auto& commanders = doc.at("commanders");
    if (commanders.size() != out.commanders.size()) throw std::runtime_error("harbinger-rules.json: expected 3 commanders");
    for (size_t i = 0; i < out.commanders.size(); ++i) {
        const auto& c = commanders[i];
        out.commanders[i] = {c.at("region").get<std::string>(), c.at("name").get<std::string>(),
                             c.at("class_name").get<std::string>(), c.at("key").get<uint32_t>(),
                             parse_u64(c.at("instance")), parse_u64(c.at("asset")),
                             parse_u64(c.at("socket")), parse_vec3(c.at("at")),
                             parse_u64(c.at("loot")), c.at("loot_name").get<std::string>()};
    }

    const auto& lobbies = doc.at("lobbies");
    if (lobbies.size() != out.lobbies.size()) throw std::runtime_error("harbinger-rules.json: expected 9 lobbies");
    for (size_t i = 0; i < out.lobbies.size(); ++i) {
        const auto& l = lobbies[i];
        const auto letter = l.at("letter").get<std::string>();
        out.lobbies[i] = {l.at("region").get<std::string>(), letter.empty() ? 'A' : letter[0],
                          l.at("action").get<int>(), parse_u64(l.at("socket")), parse_vec3(l.at("at")),
                          l.at("sets").get<uint32_t>(), l.at("entries").get<uint32_t>(),
                          l.at("lords").get<uint32_t>(), l.at("hoarders").get<uint32_t>(),
                          l.at("rare").get<std::string>(), l.at("rare_entries").get<uint32_t>(),
                          l.at("rare_always").get<bool>()};
    }

    const auto& chests = doc.at("chests");
    if (chests.size() != out.chests.size()) throw std::runtime_error("harbinger-rules.json: expected 9 chests");
    for (size_t i = 0; i < out.chests.size(); ++i) {
        const auto& ch = chests[i];
        const auto letter = ch.at("letter").get<std::string>();
        out.chests[i] = {ch.at("region").get<std::string>(), letter.empty() ? 'A' : letter[0],
                         parse_u64(ch.at("objective")), parse_u64(ch.at("set")),
                         parse_u64(ch.at("socket")), parse_vec3(ch.at("at")),
                         ch.at("yaw_deg").get<double>(), parse_u64(ch.at("component_def"))};
    }

    out.loaded = true;
}

const RulesTable& rules_table() {
    std::lock_guard lock(g_rules_mu);
    if (!g_rules.loaded) {
        const auto found = find_rules_file();
        if (found.empty()) throw std::runtime_error("design/harbinger-rules.json not loaded (call harbinger::load_rules)");
        parse_rules_into(found, g_rules);
    }
    return g_rules;
}

}  // namespace

void load_rules(const std::filesystem::path& path) {
    std::lock_guard lock(g_rules_mu);
    RulesTable next;
    parse_rules_into(path, next);
    g_rules = std::move(next);
}

const std::array<CoreObjective, 10>& core_objectives() { return rules_table().core; }

bool core_objective(uint64_t objective) {
    const auto& core = rules_table().core;
    return std::any_of(core.begin(), core.end(), [objective](const CoreObjective& c) { return c.id == objective; });
}

bool is_master(const WorldEvent& event) { return event.kind == "harbinger_master"; }

bool names_master(std::string_view words) { return same_name(words, kWord); }

std::set<uint64_t> core_quests(const WorldEvent& event) {
    std::set<uint64_t> out{event.quest};
    if (!is_master(event)) {
        for (const auto& node : event.tree) out.insert(node.quest);
        return out;
    }
    for (bool added = true; added;) {
        added = false;
        for (const auto& node : event.tree) {
            if (out.count(node.quest) || !node.parent || !out.count(node.parent)) continue;
            if (node.parent == event.quest && !core_objective(node.via)) continue;
            out.insert(node.quest);
            added = true;
        }
    }
    return out;
}

bool left_out(const WorldEvent& event, uint64_t quest, uint64_t objective) {
    return is_master(event) && quest == event.quest && !core_objective(objective);
}

bool runs(const WorldEvent& event, uint64_t quest, uint64_t objective) {
    if (!is_master(event)) return true;
    return !left_out(event, quest, objective) && core_quests(event).count(quest);
}

bool held_interact(const WorldEvent& event, uint64_t quest, const WorldObjective& objective) {
    return is_master(event) && objective.type == WorldObjectiveType::Interact && objective.optional &&
           runs(event, quest, objective.id);
}

const std::array<Region, 3>& regions() { return rules_table().regions; }

const Region* region_of_word(std::string_view word) {
    for (const auto& r : rules_table().regions)
        if (same_name(word, r.word) || same_name(word, r.code) || same_name(word, r.long_word) ||
            same_name(word, r.name))
            return &r;
    return nullptr;
}

const Region* region_of_location(uint64_t location) {
    for (const auto& r : rules_table().regions)
        if (location && r.location == location) return &r;
    return nullptr;
}

std::string region_choices() {
    const auto& list = rules_table().regions;
    std::string out;
    for (size_t i = 0; i < list.size(); ++i)
        out += std::string(i == 0 ? "" : i + 1 == list.size() ? " or " : ", ") + list[i].word +
               " (" + list[i].name + ")";
    return out;
}

const WorldSlot* region_slot(const WorldEventCatalog& catalog, const WorldEvent& event, const Region& region,
                             int* place) {
    for (size_t i = 0; i < event.slots.size(); ++i) {
        const auto* slot = catalog.slot(event.slots[i]);
        if (!slot || slot->location != region.location) continue;
        if (place) *place = static_cast<int>(i + 1);
        return slot;
    }
    return nullptr;
}

std::optional<Phase> phase_of_word(std::string_view word) {
    for (const auto phase : {Phase::P0, Phase::P1, Phase::P2, Phase::P3, Phase::Victory})
        if (same_name(word, phase_word(phase))) return phase;
    return std::nullopt;
}

std::string_view phase_word(Phase phase) {
    switch (phase) {
    case Phase::Warning: return "warning";
    case Phase::P0: return "p0";
    case Phase::P1: return "p1";
    case Phase::P2: return "p2";
    case Phase::P3: return "p3";
    case Phase::Victory: return "victory";
    }
    return "warning";
}

uint64_t phase_objective(Phase phase) { return rules_table().phases[static_cast<size_t>(phase)]; }

std::optional<Phase> phase_now(const WorldQuestRun& run) {
    if (run.quests().empty()) return std::nullopt;
    const auto& phases = rules_table().phases;
    const auto& root = run.root();
    std::optional<Phase> counting, out;
    for (size_t i = 0; i < phases.size(); ++i) {
        const auto* s = root.objective(phases[i]);
        if (!s) continue;
        if (s->counting()) counting = static_cast<Phase>(i);
        if (s->started || s->active || s->done()) out = static_cast<Phase>(i);
    }
    return counting ? counting : out;
}

Vec3 goto_point(const Region& region, const std::function<std::optional<double>(double x, double y)>& ground) {
    const double a = region.goto_bearing_deg * std::numbers::pi / 180.0;
    Vec3 out{region.gate.x + kGotoBesideCm * std::cos(a), region.gate.y + kGotoBesideCm * std::sin(a), region.gate.z};
    const auto z = ground ? ground(out.x, out.y) : std::nullopt;
    out.z = z.value_or(region.gate.z) + kGotoOverGroundCm;
    return out;
}

// ---- H1: P0 and the Exterior -------------------------------------------------------------------------------------------

std::optional<ExteriorMode> exterior_mode(std::string_view word) {
    for (const auto mode : {ExteriorMode::All, ExteriorMode::Half, ExteriorMode::P0, ExteriorMode::Off})
        if (same_name(word, exterior_mode_word(mode))) return mode;
    return std::nullopt;
}

std::string_view exterior_mode_word(ExteriorMode mode) {
    switch (mode) {
    case ExteriorMode::All: return "all";
    case ExteriorMode::Half: return "half";
    case ExteriorMode::P0: return "p0";
    case ExteriorMode::Off: return "off";
    }
    return "all";
}

bool exterior_wanted(ExteriorMode mode, std::optional<Phase> phase) {
    switch (mode) {
    case ExteriorMode::All:
    case ExteriorMode::Half: return true;
    case ExteriorMode::P0: return !phase || *phase == Phase::Warning || *phase == Phase::P0;
    case ExteriorMode::Off: return false;
    }
    return true;
}

bool entry_stands(const EventSetEntry& entry) {
    return std::any_of(entry.classes.begin(), entry.classes.end(), [](const EventSetClass& c) { return c.blueprint; });
}

std::vector<EventSetPlacement> exterior_placements(const EventExterior& exterior, const WorldEventSets& sets,
                                                   ExteriorMode mode, uint64_t place, std::vector<std::string>* skipped) {
    std::vector<EventSetPlacement> out;
    if (mode == ExteriorMode::Off) return out;
    for (size_t i = 0; i < exterior.placements.size(); ++i) {
        if (mode == ExteriorMode::Half && i % 2) continue;
        auto placement = exterior.placements[i];
        placement.location = place;
        const auto* set = sets.set(placement.set);
        std::erase_if(placement.entries, [&](const EventPlacedEntry& placed) {
            const auto* entry = set ? set->entry(placed.key) : nullptr;
            if (!entry || entry_stands(*entry)) return false;
            if (skipped)
                for (const auto& c : entry->classes) skipped->push_back(c.class_name);
            return true;
        });
        if (!placement.entries.empty()) out.push_back(std::move(placement));
    }
    return out;
}

std::set<uint64_t> exterior_sets(const EventExterior& exterior) {
    std::set<uint64_t> out;
    for (const auto& p : exterior.placements) out.insert(p.set);
    return out;
}

size_t entries_outside(const EventExterior& exterior, const WorldBox& box) {
    size_t n = 0;
    for (const auto& p : exterior.placements)
        for (const auto& e : p.entries)
            n += e.at_cm.x < box.min.x || e.at_cm.x > box.max.x || e.at_cm.y < box.min.y || e.at_cm.y > box.max.y;
    return n;
}

// ---- H4: P1's three waves ----------------------------------------------------------------------------------------------

const std::array<Wave, 3>& waves() { return rules_table().waves; }

std::set<uint64_t> leftover_sets(const WorldEventCatalog& catalog, const WorldEvent& event, uint64_t quest,
                                 uint64_t objective) {
    std::set<uint64_t> out;
    if (!is_master(event) || !objective || !runs(event, quest, objective)) return out;
    const auto* o = catalog.objective(objective);
    if (!o || !o->cleanup_actions_on_complete) return out;
    for (const auto& list : o->actions.lists)
        for (const auto& a : list)
            if (a.type == WorldActionType::ActivateSpawns)
                for (const auto& s : a.spawns)
                    if (s.set && same_name(s.despawn, "Immediate")) out.insert(s.set);
    return out;
}

// ---- H5a: P2's commander -----------------------------------------------------------------------------------------------

const std::array<Commander, 3>& commanders() { return rules_table().commanders; }

const Commander* commander_of(std::string_view region_code) {
    for (const auto& c : rules_table().commanders)
        if (same_name(region_code, c.region)) return &c;
    return nullptr;
}

// ---- H7a: P3's lobbies -------------------------------------------------------------------------------------------------

const std::array<Lobby, 9>& lobbies() { return rules_table().lobbies; }

const Lobby* lobby_of(std::string_view region_code, char letter) {
    for (const auto& l : rules_table().lobbies)
        if (same_name(region_code, l.region) && l.letter == letter) return &l;
    return nullptr;
}

char lobby_letter(std::string_view parent) {
    if (parent.size() != 6 || !same_name(parent.substr(0, 5), "Lobby")) return 0;
    const char c = parent[5];
    return c == 'A' || c == 'B' || c == 'C' ? c : 0;
}

std::vector<uint64_t> lobby_sets(const WorldEventSets& sets, std::string_view slot, char letter) {
    std::vector<uint64_t> out;
    for (const auto& p : sets.placements()) {
        if (p.objective != kP3Spawns || p.slot != slot || lobby_letter(p.anchor_parent) != letter) continue;
        const auto* set = sets.set(p.set);
        if (!set || !sets.admits(set->filter, p.location)) continue;
        if (std::find(out.begin(), out.end(), p.set) == out.end()) out.push_back(p.set);
    }
    return out;
}

// ---- H8a: P3's Blood Hoard chests --------------------------------------------------------------------------------------

const std::array<Chest, 9>& chests() { return rules_table().chests; }

const Chest* chest_of(std::string_view region_code, char letter) {
    for (const auto& c : rules_table().chests)
        if (same_name(region_code, c.region) && c.letter == letter) return &c;
    return nullptr;
}

char chest_letter(uint64_t objective) {
    for (size_t i = 0; i < kP3Chests.size(); ++i)
        if (kP3Chests[i] == objective) return static_cast<char>('A' + i);
    return 0;
}

std::optional<ChestMode> chest_mode(std::string_view word) {
    if (same_name(word, "stand_in")) return ChestMode::StandIn;
    if (same_name(word, "own")) return ChestMode::Own;
    if (same_name(word, "off")) return ChestMode::Off;
    return std::nullopt;
}

std::string_view chest_mode_word(ChestMode mode) {
    switch (mode) {
    case ChestMode::StandIn: return "stand_in";
    case ChestMode::Own: return "own";
    case ChestMode::Off: return "off";
    }
    return "off";
}

std::string_view chest_open_class(ChestMode mode) {
    switch (mode) {
    case ChestMode::StandIn: return kStandInChestClassPath;
    case ChestMode::Own: return kBloodHoardChestClassPath;
    case ChestMode::Off: return {};
    }
    return {};
}

}  // namespace aoc::dynamic_events::harbinger
