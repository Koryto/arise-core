// The item ledger's derivation (src/items/inventory_ledger.h, docs/item-ledger.md): the movements between two states
// of one inventory, and the refusal of one instance in two slots. No database; the rows these movements become are
// tested in test_item_ledger_db.
#include "items/inventory_ledger.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::items;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

ItemInstance stack(const std::string& id, uint32_t quantity, uint64_t item = 0x3001) {
    return ItemInstance{id, {item, 0}, std::nullopt, quantity};
}

InventorySnapshot empty() {
    InventorySnapshot state;
    state.owner_id = "anna";
    state.class_name = "Fighter";
    state.backpack_capacity = 10;
    return state;
}

template <class F>
bool refuses(F&& action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

}  // namespace

int main() {
    try {
        const auto none = empty();

        // Nothing changed, nothing to book: a save of the same items writes no lines.
        auto held = empty();
        held.backpack.emplace(0, stack("a", 5));
        held.equipment.emplace(EquipSlot::Chest, stack("chest", 1, 0x1001));
        check(movements(held, held).empty(), "the same state twice has no movements");
        check(movements(none, none).empty(), "two empty states have no movements");
        std::cout << "  [ok] an unchanged inventory books nothing\n";

        // Everything in a new inventory appeared from outside it; everything that left went outside.
        const auto appeared = movements(none, held);
        check(appeared.size() == 2, "two stacks appeared");
        check(appeared[0] == LedgerMovement{"a", {0x3001, 0}, 5, "", "backpack:0"}, "the backpack stack appeared, +5");
        check(appeared[1].instance_id == "chest" && appeared[1].from.empty() &&
                  appeared[1].to == "equipment:" + std::to_string(static_cast<unsigned>(EquipSlot::Chest)) &&
                  appeared[1].quantity_delta == 1,
              "the chest piece appeared in its equipment slot, +1");
        const auto left = movements(held, none);
        check(left.size() == 2 && left[0] == LedgerMovement{"a", {0x3001, 0}, -5, "backpack:0", ""},
              "the backpack stack left, -5");
        std::cout << "  [ok] appearing and leaving are booked from and to outside\n";

        // A stack that changes slot: one line, delta 0, both places. One that grows or shrinks: the change, signed.
        auto moved = held;
        moved.backpack.clear();
        moved.backpack.emplace(7, stack("a", 5));
        const auto relocated = movements(held, moved);
        check(relocated.size() == 1 && relocated[0] == LedgerMovement{"a", {0x3001, 0}, 0, "backpack:0", "backpack:7"},
              "a move between slots is one line with delta 0");
        auto spent = held;
        spent.backpack.at(0).quantity = 2;
        const auto shrunk = movements(held, spent);
        check(shrunk.size() == 1 && shrunk[0] == LedgerMovement{"a", {0x3001, 0}, -3, "backpack:0", "backpack:0"},
              "a stack that shrank by 3 books -3 in place");
        check(movements(spent, held)[0].quantity_delta == 3, "and growing back books +3");
        std::cout << "  [ok] moves and stack changes are booked with their signed delta\n";

        // Into a resource bag: its place names the bag's slot and the slot inside it.
        auto bagged = held;
        bagged.backpack.clear();
        bagged.resource_bags[EquipSlot::ResourceBag].emplace(3, stack("a", 5));
        const auto into_bag = movements(held, bagged);
        check(into_bag.size() == 1 &&
                  into_bag[0].to == "bag" + std::to_string(static_cast<unsigned>(EquipSlot::ResourceBag)) + ":3",
              "a stack moved into a bag is booked to bagN:slot");
        std::cout << "  [ok] a resource bag's slot is its own place\n";

        // The quest storage (docs/inventory-domain.md "Quest items") is a place of its own, quest:slot. A quest item
        // arrives there and leaves from there, and the login's sort of an older character moves one out of the
        // backpack into it under the same instance id: one line with delta 0.
        auto questing = held;
        questing.quest.emplace(4, stack("q", 2, 0x5001));
        const auto quest_in = movements(held, questing);
        check(quest_in.size() == 1 && quest_in[0] == LedgerMovement{"q", {0x5001, 0}, 2, "", "quest:4"},
              "a quest item that arrives is booked to quest:slot");
        const auto quest_out = movements(questing, held);
        check(quest_out.size() == 1 && quest_out[0] == LedgerMovement{"q", {0x5001, 0}, -2, "quest:4", ""},
              "a quest item that leaves is booked from quest:slot");
        auto sorted = held;
        sorted.backpack.clear();
        sorted.quest.emplace(0, stack("a", 5));
        const auto into_quest = movements(held, sorted);
        check(into_quest.size() == 1 && into_quest[0] == LedgerMovement{"a", {0x3001, 0}, 0, "backpack:0", "quest:0"},
              "a stack sorted into the quest storage is one line with delta 0");
        std::cout << "  [ok] the quest storage's slot is its own place\n";

        // The same instance in two slots is refused, in either state, and by require_unique_instances.
        auto duplicated = held;
        duplicated.backpack.emplace(1, stack("a", 5));
        check(refuses([&] { require_unique_instances(duplicated); }), "one instance in two backpack slots is refused");
        check(refuses([&] { movements(none, duplicated); }), "a duplicated after-state has no movements, it throws");
        check(refuses([&] { movements(duplicated, none); }), "a duplicated before-state throws too");
        auto across = held;
        across.resource_bags[EquipSlot::ResourceBag].emplace(0, stack("chest", 1, 0x1001));
        check(refuses([&] { require_unique_instances(across); }), "one instance equipped and in a bag is refused");
        auto in_quest_too = held;
        in_quest_too.quest.emplace(0, stack("a", 5));
        check(refuses([&] { require_unique_instances(in_quest_too); }),
              "one instance in the backpack and the quest storage is refused");
        require_unique_instances(held);
        require_unique_instances(questing);
        std::cout << "  [ok] one instance in two places is refused\n";

        std::cout << "test_inventory_ledger: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_inventory_ledger: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
