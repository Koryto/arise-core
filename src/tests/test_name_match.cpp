// fold_name and match_name (world/name_match.h): the one way a GM command
// matches a typed name -- `!goto`'s shrines, `!nodelevel`'s nodes and the
// fragments `!grant` offers. Its callers' own tests (test_player_teleport,
// test_ability_component, test_node_level_service) pin it on real records;
// this pins the rule on its own.
#include "world/name_match.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using aoc::world::fold_name;
using aoc::world::match_name;

namespace {

struct Thing {
    std::string name;
    std::string shown;
};

auto both_names(const Thing& thing) { return std::array<std::string_view, 2>{thing.name, thing.shown}; }

std::vector<const Thing*> pointers(const std::vector<Thing>& things) {
    std::vector<const Thing*> out;
    for (const auto& thing : things) out.push_back(&thing);
    return out;
}

} // namespace

int main() {
    // Lower case, underscores as spaces, runs of spaces as one, none at the ends.
    assert(fold_name("NODE_ANV_Kal_Torhum") == "node anv kal torhum");
    assert(fold_name("  Kal   Torhum  ") == "kal torhum");
    assert(fold_name("__") == "" && fold_name("") == "");

    const std::vector<Thing> things{
        {"Verra_RVR_Joeva", "Joeva"},
        {"Verra_TUR_Harbor_East", "Eastern Harbor"},
        {"Verra_TUR_Harbor_South", "Southern Harbor"},
        {"Bonfire", "Bonfire"},
        {"Bonfire_Trade_Outpost", "Bonfire Trade Outpost"},
    };
    const auto all = pointers(things);

    // Either name, exactly, in any case and with underscores as spaces.
    auto match = match_name(all, "verra rvr joeva", both_names);
    assert(match.found == &things[0] && match.candidates.empty());
    match = match_name(all, "JOEVA", both_names);
    assert(match.found == &things[0]);

    // An exact name wins over the longer names it is part of.
    match = match_name(all, "bonfire", both_names);
    assert(match.found == &things[3] && match.candidates.empty());

    // A fragment one item holds is that item; one several hold is refused
    // with all of them, in the order given.
    match = match_name(all, "outpost", both_names);
    assert(match.found == &things[4]);
    match = match_name(all, "harbor", both_names);
    assert(!match.found && match.candidates.size() == 2);
    assert(match.candidates[0] == &things[1] && match.candidates[1] == &things[2]);

    // Nothing matched, or nothing typed, is nothing found.
    match = match_name(all, "Lionhold", both_names);
    assert(!match.found && match.candidates.empty());
    match = match_name(all, " _ ", both_names);
    assert(!match.found && match.candidates.empty());

    std::cout << "test_name_match: names fold to lower case with underscores as spaces, an exact "
                 "name wins, a fragment one item holds is found, one several hold lists them in "
                 "order, ok\n";
}
