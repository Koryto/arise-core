// How the words of an EquipmentService refusal are read, in the two places that read them: aoc::items::store_says_no_room (items/store_refusal.h: a plot craft, the fast craft, a processing station's
// claim) and commodity_crates::payout_refusal_callout (crate_sale.h: a crate sale's payout), which reads the same words and adds "resource bag". EquipmentService throws the words (craft_items for a
// grant with no place, items/equipment_service.cpp), so the table below holds each one to be still thrown there: a refusal that is reworded fails this test and not a player's bags.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/commodity_crates/net/crate_sale.h"
#include "items/store_refusal.h"

#include <cstddef>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

namespace {

struct Wording {
    const char* text;      // what EquipmentService throws
    const char* thrown_at; // where, in items/equipment_service.cpp
    bool no_room;          // store_says_no_room: "room" or "full" in it
    bool no_place;         // payout_refusal_callout: "Your bags have no room for the payout."; else "The vendor could not take the crate."
};

const Wording kWordings[] = {
    {"Backpack full", ":724, :1032: a consumable (a Seal of Valor) with no free cell in the backpack", true, true},
    {"Quest items full", ":724, :1030: the quest storage", true, true},
    {"No room in the worn resource bags", ":1031: a resource (the Verdant Flux) with no cell in the worn bags", true, true},
    {"No room in the worn resource bags for that quantity", ":723, :752", true, true},
    // No bag is worn that could take the item: not "room" or "full", so a plot craft tells it as the station not packing the crate (test_station_crate_pack); a crate sale's payout has no place.
    {"No resource bag with a known grid is worn", ":979", false, true},
    {"No worn resource bag accepts this item", ":980", false, true},
    {"The given-up item is not worn", ":994: the crate left the back before the commit", false, false},
    {"Unknown backpack item", ":209", false, false},
    {"An output makes at least one", ":1001", false, false},
    {"No creation policy for a crafted item", ":1003", false, false},
    {"Quantity exceeds the item's stack limit", ":702, :735, :754", false, false},
};

}  // namespace

int main() {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/src/items/equipment_service.cpp");
    if (!in) {
        std::cerr << "test_store_refusal: src/items/equipment_service.cpp is missing\n";
        return 2;
    }
    const std::string equipment{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const std::string no_room = "Your bags have no room for the payout.", not_taken = "The vendor could not take the crate.";

    size_t failed = 0;
    const auto expect = [&](bool ok, const std::string& text, const std::string& what) {
        if (ok) return;
        ++failed;
        std::cerr << "test_store_refusal: FAILED: \"" << text << "\": " << what << "\n";
    };
    for (const auto& wording : kWordings) {
        const std::string text = wording.text;
        expect(equipment.find("\"" + text + "\"") != std::string::npos, text,
               std::string("is no longer thrown by items/equipment_service.cpp (it was thrown at ") + wording.thrown_at + ")");
        expect(aoc::items::store_says_no_room(text) == wording.no_room, text, "store_says_no_room reads it another way");
        expect(aoc::commodity_crates::payout_refusal_callout(text) == (wording.no_place ? no_room : not_taken), text, "payout_refusal_callout tells it another way");
    }
    // Words of no EquipmentService refusal: a refusal of the database (the purse tiers' store) is no bags' fault either.
    for (const std::string text : {"the database refused the write", ""}) {
        expect(!aoc::items::store_says_no_room(text), text, "store_says_no_room reads the database's words as no room");
        expect(aoc::commodity_crates::payout_refusal_callout(text) == not_taken, text, "payout_refusal_callout tells the database's words as no room");
    }

    std::cout << "test_store_refusal: " << (sizeof(kWordings) / sizeof(kWordings[0])) << " wordings, " << failed << " failed\n";
    return failed ? 1 : 0;
}
