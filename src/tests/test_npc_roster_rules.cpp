// The spawn's own NPCs stand once. config/npcs.json (the NPC roster) was stood for every connection on top of the villagers
// that world.json (the bundled monster population) already stands at the spawn, so a login showed each of them twice. The
// decision for the starting area is to remove "The 10 at the spawn", the roster's non-goblin entries: while the bundled
// population is up, the login's NativeNpcs row stands nothing of the roster. When that holds, and the census behind it, are
// in net/npc/npc_roster_rules.h. So is the rule for the GM's default archetype (a bare !spawn, the body of a !bot): the
// first ambient entry of the same roster, in the file's own order. By id it was the fake merchant until that entry was
// removed, and by id it would now be a goblin. Pinned here:
//
//   1. The rule, driven over all eight values of its three inputs: true for the bundled population alone, false for every
//      login that names a population or a roster or has no population up -- the roster stands as written there.
//   2. The NativeNpcs row (net/emitters/world_bootstrap_emitter.cpp) asks the host first and stands down with `return true;`
//      before it loads the roster; the per-entry skip of Goblin_LanguidGoblin that stood there is gone.
//   3. GameServer's answer (net/game_server/game_server.cpp) hands the rule its three inputs, each the right way round, and
//      the old name of the question, source_goblin_population_active, is in neither file.
//   4. The default archetype's rule, driven over placements built here: the first ambient entry in the roster's own order,
//      not the first by id; an entry of another role is passed over; "" when there is none.
//   5. The bundled roster, read through load_npc_roster: its default is Node_Villager_M, where the id order of the map
//      GameServer keeps the roster in gives Goblin_LanguidGoblin; the merchant placeholder is gone and sixteen entries stay.
//   6. GameServer's default (net/game_server/game_server.cpp): fightable_roster() sets it from the entries as the file lists
//      them, and default_spawn_archetype() answers it, after the roster is loaded, without a rule of its own.
//
// 2, 3 and 6 are pinned by reading the source (AOC_REPO_ROOT), as test_class_pass_pins does, because none can be driven
// here: GameServer needs a database to construct, and dispatch_one is a switch over every bootstrap emitter, built into the
// server itself, which the tests that need a WorldBootstrapEmitter stub (test_world_bootstrap_stop, test_connection_drivers).
// The code read leaves out its // comments, so a marker only a comment names, or commented-out code still names, is no hit.
#undef NDEBUG
#include "net/npc/npc_roster_file.h"
#include "net/npc/npc_roster_rules.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr auto npos = std::string::npos;

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) std::cerr << "cannot read " << path.string() << "\n";
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

// The text from the first `first` to the next `last` after it. `last` is looked for from the end of `first`, which may begin
// with it: the label `case EmissionMode::NativeNpcs: {` starts with the text of the next label, and a search from its start
// would stop there with an empty text, in which every "does not occur" check below passes.
std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    if (begin == npos) std::cerr << "the source has no \"" << first << "\"\n";
    assert(begin != npos);
    const auto end = source.find(last, begin + first.size());
    if (end == npos) std::cerr << "the source has no \"" << last << "\" after \"" << first << "\"\n";
    assert(end != npos);
    return source.substr(begin, end - begin);
}

// The text without its // comments; every line keeps its end. None of the text read below holds a // inside a string.
std::string without_comments(std::string_view source) {
    std::string out;
    while (!source.empty()) {
        const auto line_end = source.find('\n');
        auto line = source.substr(0, line_end);
        if (const auto comment = line.find("//"); comment != npos) line = line.substr(0, comment);
        out.append(line);
        if (line_end == npos) break;
        out.push_back('\n');
        source.remove_prefix(line_end + 1);
    }
    return out;
}

// population_replaces_roster over its three inputs, in the order of NpcRosterContext.
bool replaces(bool population_up, bool population_named, bool roster_named) {
    aoc::net::NpcRosterContext context;
    context.population_up = population_up;
    context.population_named = population_named;
    context.roster_named = roster_named;
    return aoc::net::population_replaces_roster(context);
}

// A roster entry of the given id, archetype and role; the rest of it is what a roster file leaves to the defaults.
aoc::world::NpcPlacement entry(const char* id, const char* archetype,
                               aoc::world::NpcRole role = aoc::world::NpcRole::Ambient) {
    aoc::world::NpcPlacement placement;
    placement.id = id;
    placement.archetype = archetype;
    placement.role = role;
    return placement;
}

// What default_spawn_archetype answered before the rule moved to npc_roster_rules.h: the first ambient entry of the map
// GameServer keeps the roster in (fightable_roster, a std::map keyed by id), so the first by id.
std::string first_ambient_by_id(const std::vector<aoc::world::NpcPlacement>& placements) {
    std::map<std::string, aoc::world::NpcPlacement> by_id;
    for (const auto& placement : placements) by_id[placement.id] = placement;
    for (const auto& [id, placement] : by_id)
        if (placement.role == aoc::world::NpcRole::Ambient) return placement.archetype;
    return {};
}

// The helpers on text of their own: a region that came back empty would let every "does not occur" below pass.
void the_helpers_cut_the_text_the_pins_read() {
    // `first` begins with `last`, as the case label does: the text runs to the NEXT `last`, not to the one `first` starts with.
    assert(between("A case X: { one case Y: { two", "case X: {", "case ") == "case X: { one ");
    assert(without_comments("code // comment\n// whole line\nmore\r\n") == "code \n\nmore\r\n");
    // A function body, as the default archetype's pins cut it, ends at its closing brace in column 0, not at one inside.
    assert(between("int f() {\n    if (x) {\n    }\n    return 1;\n}\nint g() {\n}\n", "int f() {", "\n}") ==
           "int f() {\n    if (x) {\n    }\n    return 1;");
}

// 1. The rule, over all eight values of (population up, population named, roster named).
void the_rule_is_true_for_the_bundled_population_alone() {
    // The bundled population is up and no operator named anything: world.json stands the spawn's villagers, so the roster is
    // not stood.
    assert(replaces(true, false, false) && "the bundled population alone replaces the roster");

    // --monster-population named a population: the operator chose what stands, so the roster stands as written.
    assert(!replaces(true, true, false) && "a named population leaves the roster standing");
    // --npc-config named a roster: the operator's own roster stands.
    assert(!replaces(true, false, true) && "a named roster stands");
    // No population is up (--no-monster-population): nothing else stands the spawn's villagers, so the roster stands.
    assert(!replaces(false, false, false) && "with no population up the roster stands");

    // The four values left of the eight. None is the bundled population alone, so the roster stands in each.
    assert(!replaces(true, true, true) && "a named population and a named roster, population up: the roster stands");
    assert(!replaces(false, true, false) && "a named population that is not up: the roster stands");
    assert(!replaces(false, false, true) && "a named roster and no population up: the roster stands");
    assert(!replaces(false, true, true) && "a named population and a named roster, none up: the roster stands");

    // A context nobody filled in is the login with no population up: the roster stands.
    assert(!aoc::net::population_replaces_roster(aoc::net::NpcRosterContext{}) &&
           "a context nobody filled in leaves the roster standing");
}

// 2. The NativeNpcs row of the login bootstrap, in net/emitters/world_bootstrap_emitter.cpp.
void the_emitter_asks_before_it_loads_the_roster(const std::string& emitter_source) {
    const std::string row =
        without_comments(between(emitter_source, "case EmissionMode::NativeNpcs: {", "case EmissionMode::"));

    // The row asks the host whether the population replaces the roster, and yes ends the row. The condition is the question
    // as asked, not its negation: `!` here would stand the roster only when the population stands the same villagers.
    const auto asks = row.find("if (host_.population_replaces_npc_roster()) {");
    assert(asks != npos && "the NativeNpcs row asks the host whether the population replaces the roster");

    // It asks before it reads config/npcs.json ...
    const auto loads = row.find("load_npc_roster(");
    assert(loads != npos && "the NativeNpcs row still loads the roster when the population does not replace it");
    assert(asks < loads && "the NativeNpcs row asks the host before it loads the roster");

    // ... and answers yes with `return true;`: the row succeeded and the login goes on. `return false;` would fail the whole
    // bootstrap, and no return would load the roster after all.
    const auto stands_down = row.find("return true;", asks);
    assert(stands_down != npos && stands_down < loads && "the NativeNpcs row returns true before it loads the roster");

    // The skip it replaced -- the old test goblins, one entry at a time inside the loop -- is gone with their archetype.
    assert(row.find("Goblin_LanguidGoblin") == npos && "the NativeNpcs row skips goblins entry by entry again");
}

// 3. GameServer's answer to that question, in net/game_server/game_server.cpp, and the old name of the question.
void the_host_hands_the_rule_its_three_inputs(const std::string& emitter_source, const std::string& server_source) {
    const std::string answer = without_comments(
        between(server_source, "bool GameServer::population_replaces_npc_roster() const {", "\n}"));

    assert(answer.find("population_replaces_roster(") != npos && "GameServer answers through npc_roster_rules.h's rule");
    // The three inputs, each the right way round. Without its `!`, population_named would say that a population was named
    // exactly when none was, and the roster would stand beside the bundled population's villagers again.
    assert(answer.find(".population_up = population_initialized_") != npos &&
           "population_up is the population being initialized");
    assert(answer.find(".population_named = !config_.monster_population.empty()") != npos &&
           "population_named is a monster population the operator named");
    assert(answer.find(".roster_named = config_.npc_roster_explicit") != npos &&
           "roster_named is a roster the operator named");

    // The question was renamed, not given a second name: the old one is in neither file, comments included.
    assert(emitter_source.find("source_goblin_population_active") == npos &&
           "the emitter still names source_goblin_population_active");
    assert(server_source.find("source_goblin_population_active") == npos &&
           "GameServer still names source_goblin_population_active");
}

// 4. The default archetype's rule (roster_default_archetype), over placements built here.
void the_default_archetype_is_the_first_ambient_entry_in_the_files_order() {
    using aoc::net::roster_default_archetype;
    using aoc::world::NpcPlacement;
    using aoc::world::NpcRole;

    // The file lists b before a, so b's archetype is the default. The map GameServer keeps the roster in is ordered by id
    // and would answer a's; the second check is what makes this case tell the two orders apart, since the first proves
    // nothing about a rule that sorts by id if the two orders agree on these entries.
    const std::vector<NpcPlacement> b_then_a = {entry("b", "Listed_First"), entry("a", "Listed_Second")};
    assert(roster_default_archetype(b_then_a) == "Listed_First" && "the default is not the file's first ambient entry");
    assert(first_ambient_by_id(b_then_a) == "Listed_Second" && "the id order and the file's order agree on these entries");

    // An entry that is not ambient is passed over, even where it leads the file: the vendor is first, and the villager
    // after it is the default.
    const std::vector<NpcPlacement> vendor_first = {entry("shop", "Listed_Vendor", NpcRole::Vendor),
                                                    entry("villager", "Listed_Villager")};
    assert(roster_default_archetype(vendor_first) == "Listed_Villager" && "a vendor is the default archetype");

    // Nothing to default to: an empty roster, and a roster with no ambient entry. "" is what the callers read as none (!bot
    // answers that no creature archetype is available to draw a bot with).
    const std::vector<NpcPlacement> nothing{};
    assert(roster_default_archetype(nothing).empty() && "an empty roster has a default archetype");
    const std::vector<NpcPlacement> vendors_only = {entry("shop", "Listed_Vendor", NpcRole::Vendor)};
    assert(roster_default_archetype(vendors_only).empty() && "a roster with no ambient entry has a default archetype");
}

// 5. The bundled roster, config/npcs.json, read through the loader the server reads it with.
void the_bundled_roster_defaults_to_the_villager_it_lists_first(const std::filesystem::path& root) {
    const auto loaded = aoc::net::load_npc_roster((root / "config/npcs.json").string());
    const auto& placements = loaded.roster.placements();

    // spawn-villager, a Node_Villager_M, leads the file, so a bare !spawn and the body of a !bot are still drawn as the
    // villager they were drawn as with the merchant placeholder in the roster.
    assert(aoc::net::roster_default_archetype(placements) == "Node_Villager_M" &&
           "the bundled roster's default archetype is not the villager that leads the file");

    // The merchant placeholder is gone, and the roster is the sixteen entries its removal left.
    assert(loaded.roster.find("aela-merchant-placeholder") == nullptr &&
           "the merchant placeholder stands in the roster again");
    assert(placements.size() == 16 && "the bundled roster does not hold the sixteen entries the merchant's removal left");
}

// 6. GameServer's default archetype, in net/game_server/game_server.cpp: set where the roster is loaded, answered by
// default_spawn_archetype.
void the_host_takes_its_default_archetype_from_the_roster_file(const std::string& server_source) {
    // fightable_roster() sets it where it loads the roster, from the loaded list in the order the file has it. The rule
    // takes a std::vector and not the std::map the roster is kept in, so the id order cannot come back through it.
    const std::string loader = without_comments(between(server_source, "GameServer::fightable_roster() {", "\n}"));
    assert(loader.find("roster_default_archetype_ = aoc::net::roster_default_archetype(") != npos &&
           "fightable_roster() does not set the default archetype through roster_default_archetype");

    // default_spawn_archetype() answers that member ...
    const std::string answer =
        without_comments(between(server_source, "std::string GameServer::default_spawn_archetype() {", "\n}"));
    const auto returns = answer.find("return roster_default_archetype_;");
    assert(returns != npos && "default_spawn_archetype() does not answer the roster's default archetype");

    // ... after it has loaded the roster: fightable_roster() sets the member and nothing else does, so a body that only
    // returned it would answer "" until something else had read the roster.
    const auto loads = answer.find("fightable_roster()");
    assert(loads != npos && loads < returns && "default_spawn_archetype() answers before the roster is loaded");

    // ... and it holds no rule of its own: not the role test, and not the walk over the map in the id order it was.
    assert(answer.find("NpcRole::Ambient") == npos && "default_spawn_archetype() picks the ambient entry itself again");
    assert(answer.find("for (") == npos && "default_spawn_archetype() walks the roster map again");
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto emitter = read_source(root / "src/net/emitters/world_bootstrap_emitter.cpp");
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");

    the_helpers_cut_the_text_the_pins_read();
    the_rule_is_true_for_the_bundled_population_alone();
    the_emitter_asks_before_it_loads_the_roster(emitter);
    the_host_hands_the_rule_its_three_inputs(emitter, server);
    the_default_archetype_is_the_first_ambient_entry_in_the_files_order();
    the_bundled_roster_defaults_to_the_villager_it_lists_first(root);
    the_host_takes_its_default_archetype_from_the_roster_file(server);

    std::cout << "test_npc_roster_rules: all checks passed\n";
    return 0;
}
