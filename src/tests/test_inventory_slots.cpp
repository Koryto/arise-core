// Inventory slot definitions, classification helpers, catalog rules and container constraints.
#include "items/inventory.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#undef NDEBUG
#include <cassert>

using namespace aoc::items;

template <typename E = std::invalid_argument, typename F>
static void expect_throw(F&& f) {
    bool caught = false;
    try {
        f();
    } catch (const E&) {
        caught = true;
    } catch (...) {
        caught = false;
    }
    assert(caught);
}

static std::string make_id(uint64_t val) {
    char buf[33];
    std::snprintf(buf, sizeof(buf), "%032llx", static_cast<unsigned long long>(val));
    return std::string(buf);
}

// expect_throw for a refusal whose words are the contract: it throws std::invalid_argument saying exactly `message`.
template <typename F>
static void expect_refusal(F&& f, const std::string& message) {
    std::string thrown = "nothing was thrown";
    try {
        f();
    } catch (const std::invalid_argument& error) {
        thrown = error.what();
    } catch (...) {
        thrown = "something other than an invalid_argument was thrown";
    }
    if (thrown != message) std::cerr << "expected \"" << message << "\", got \"" << thrown << "\"\n";
    assert(thrown == message);
}

// CharacterInventory::take_quantity: `quantity` of an owned stack in the backpack, the quest storage or a worn resource bag, never worn equipment. A part shrinks
// the stack, all of it removes the stack, a bag it empties is not stored, and a refusal publishes nothing.
static void check_take_quantity() {
    StartingEquipmentCatalog cat({{"Fighter", {{EquipSlot::Chest, {100, 0}}}}});
    cat.allow({500, 0}, EquipSlot::ResourceBag);
    cat.allow({502, 0}, EquipSlot::ResourceBag1);
    cat.allow_item({300, 0});
    const ItemCreationState valid_cs{0, 100.0f, 1000};

    // Carries a stack in the backpack, one in the quest storage, one in the first worn bag and two in the second; wears a chest piece and both bags.
    InventorySnapshot held_snap;
    held_snap.owner_id = "hero";
    held_snap.class_name = "Fighter";
    held_snap.backpack_capacity = 10;
    held_snap.starting_equipment_granted = true;
    held_snap.revision = 7;
    held_snap.backpack[0] = ItemInstance{make_id(201), {300, 0}, valid_cs, 5};
    held_snap.quest[0] = ItemInstance{make_id(202), {300, 0}, valid_cs, 3};
    held_snap.equipment[EquipSlot::Chest] = ItemInstance{make_id(203), {100, 0}, valid_cs, 1};
    held_snap.equipment[EquipSlot::ResourceBag] = ItemInstance{make_id(204), {500, 0}, valid_cs, 1};
    held_snap.equipment[EquipSlot::ResourceBag1] = ItemInstance{make_id(205), {502, 0}, valid_cs, 1};
    held_snap.resource_bags[EquipSlot::ResourceBag][0] = ItemInstance{make_id(206), {300, 0}, valid_cs, 4};
    held_snap.resource_bags[EquipSlot::ResourceBag1][0] = ItemInstance{make_id(207), {300, 0}, valid_cs, 2};
    held_snap.resource_bags[EquipSlot::ResourceBag1][1] = ItemInstance{make_id(208), {300, 0}, valid_cs, 6};
    CharacterInventory held("hero", "Fighter", 10);
    held.restore(cat, held_snap);
    auto expected = held_snap;
    assert(held.snapshot() == expected);

    // Refused: with the words it throws, and with the inventory, revision included, as it was.
    const auto refused = [&](const std::string& id, uint32_t quantity, const std::string& message) {
        expect_refusal([&]{ held.take_quantity(id, quantity); }, message);
        assert(held.snapshot() == expected && held.revision() == expected.revision);
    };
    refused(make_id(201), 0, "Nothing to take");
    refused(make_id(999), 0, "Nothing to take");
    refused(make_id(999), 1, "Unknown owned item");
    refused(make_id(203), 1, "Unknown owned item");  // a worn item
    refused(make_id(204), 1, "Unknown owned item");  // a worn bag
    refused(make_id(201), 6, "The stack holds less than is taken");  // the backpack's stack holds 5
    refused(make_id(202), 4, "The stack holds less than is taken");  // the quest storage's holds 3
    refused(make_id(206), 5, "The stack holds less than is taken");  // the first bag's holds 4

    // Taken: one revision for each take.
    const auto took = [&](const std::string& id, uint32_t quantity) {
        held.take_quantity(id, quantity);
        ++expected.revision;
    };
    took(make_id(201), 2);  // a part of the backpack's stack
    expected.backpack.at(0).quantity = 3;
    assert(held.snapshot() == expected);
    took(make_id(201), 3);  // all of it
    expected.backpack.erase(0);
    assert(held.snapshot() == expected);
    took(make_id(202), 1);  // the quest storage's stack, a part and then all of it
    expected.quest.at(0).quantity = 2;
    assert(held.snapshot() == expected);
    took(make_id(202), 2);
    expected.quest.erase(0);
    assert(held.snapshot() == expected);
    took(make_id(206), 1);  // a stack in a worn bag
    expected.resource_bags.at(EquipSlot::ResourceBag).at(0).quantity = 3;
    assert(held.snapshot() == expected);
    took(make_id(208), 6);  // all of one of the second bag's two stacks: the bag keeps the other
    expected.resource_bags.at(EquipSlot::ResourceBag1).erase(1);
    assert(held.snapshot() == expected);
    assert(held.snapshot().resource_bags.at(EquipSlot::ResourceBag1).size() == 1);
    took(make_id(207), 2);  // its last: a bag that goes empty is not stored, so the snapshot is one with no entry for that bag
    expected.resource_bags.erase(EquipSlot::ResourceBag1);
    assert(held.snapshot() == expected);
    assert(!held.snapshot().resource_bags.contains(EquipSlot::ResourceBag1) && held.snapshot().has_resource_bag(EquipSlot::ResourceBag1));
    assert(held.snapshot().resource_bags.contains(EquipSlot::ResourceBag));
}

// InventorySnapshot::take_carried: up to `quantity` off the carried stack with an id -- in the backpack, the quest storage or a worn resource bag, never worn
// equipment -- and the answer is what that stack held. A plain snapshot, unlike an inventory, can hold one id twice, which says where the walk starts.
static void check_take_carried() {
    const ItemCreationState valid_cs{0, 100.0f, 1000};
    const auto stack = [&](uint64_t id, uint32_t quantity) { return ItemInstance{make_id(id), {300, 0}, valid_cs, quantity}; };

    // Carries a stack in the backpack, one in the quest storage, one in the first worn bag and two in the second; wears a chest piece.
    InventorySnapshot snap;
    snap.backpack[0] = stack(301, 5);
    snap.quest[0] = stack(302, 3);
    snap.resource_bags[EquipSlot::ResourceBag][0] = stack(303, 4);
    snap.resource_bags[EquipSlot::ResourceBag1][0] = stack(304, 2);
    snap.resource_bags[EquipSlot::ResourceBag1][1] = stack(305, 6);
    snap.equipment[EquipSlot::Chest] = stack(306, 1);
    auto expected = snap;

    assert(snap.take_carried(make_id(301), 2) == 5u);  // a part: the stack keeps the rest
    expected.backpack.at(0).quantity = 3;
    assert(snap == expected);
    assert(snap.take_carried(make_id(301), 3) == 3u);  // all of it: the stack leaves its container
    expected.backpack.erase(0);
    assert(snap == expected);
    assert(snap.take_carried(make_id(302), 9) == 3u);  // more than it holds: the answer says what it held, and the stack leaves
    expected.quest.erase(0);
    assert(snap == expected);
    assert(!snap.take_carried(make_id(999), 1));  // an id no carried container holds
    assert(snap == expected);
    assert(!snap.take_carried(make_id(306), 1));  // the id of a worn item
    assert(snap == expected);

    // A bag the take empties leaves resource_bags, so the snapshot is one with no entry for it; another bag with cells stays.
    assert(snap.take_carried(make_id(303), 4) == 4u);
    expected.resource_bags.erase(EquipSlot::ResourceBag);
    assert(snap == expected);
    assert(!snap.resource_bags.contains(EquipSlot::ResourceBag) && snap.resource_bags.contains(EquipSlot::ResourceBag1));
    assert(snap.take_carried(make_id(305), 6) == 6u);  // one of the second bag's two stacks: the bag keeps the other
    expected.resource_bags.at(EquipSlot::ResourceBag1).erase(1);
    assert(snap == expected);
    assert(snap.resource_bags.at(EquipSlot::ResourceBag1).size() == 1);
    assert(snap.take_carried(make_id(304), 2) == 2u);  // its last
    expected.resource_bags.erase(EquipSlot::ResourceBag1);
    assert(snap == expected && snap.resource_bags.empty());

    // The walk is for_each_carried's: the backpack by slot, the quest storage, then each worn bag in bag order, by slot. One id on five carried stacks and on
    // a worn item; each stack has a quantity of its own, so the answer says which one a take came from.
    InventorySnapshot twins;
    const auto twin = [&](uint32_t quantity) { return ItemInstance{make_id(310), {300, 0}, valid_cs, quantity}; };
    twins.resource_bags[EquipSlot::ResourceBag1][0] = twin(15);
    twins.resource_bags[EquipSlot::ResourceBag][2] = twin(14);
    twins.quest[0] = twin(13);
    twins.backpack[4] = twin(12);
    twins.backpack[1] = twin(11);
    twins.equipment[EquipSlot::Chest] = twin(99);
    std::vector<uint32_t> visited;
    twins.for_each_carried([&](const ItemInstance& item) { visited.push_back(item.quantity); });
    assert((visited == std::vector<uint32_t>{11, 12, 13, 14, 15}));
    std::vector<uint32_t> taken;
    while (const auto held = twins.take_carried(make_id(310), 1000)) taken.push_back(*held);
    assert(taken == visited);
    assert(twins.backpack.empty() && twins.quest.empty() && twins.resource_bags.empty());
    assert(twins.equipment.at(EquipSlot::Chest).quantity == 99);
}

int main() {
    // Verify all 43 declared EquipSlot members are supported (CargoHold is the
    // trade crate's back slot, used by mule crates).
    const std::array<EquipSlot, 43> declared_slots = {
        EquipSlot::Helmet, EquipSlot::Chest, EquipSlot::Wrists, EquipSlot::Hands, EquipSlot::Legs,
        EquipSlot::Feet, EquipSlot::Shoulders, EquipSlot::Back, EquipSlot::Belt,
        EquipSlot::RingRight, EquipSlot::RingLeft, EquipSlot::Necklace, EquipSlot::EarRight, EquipSlot::EarLeft,
        EquipSlot::Primary, EquipSlot::Secondary, EquipSlot::Ranged, EquipSlot::RangedOffHand,
        EquipSlot::Shirt, EquipSlot::Undergarment, EquipSlot::ToolBelt,
        EquipSlot::ResourceBag, EquipSlot::ResourceBag1, EquipSlot::ResourceBag2,
        EquipSlot::Pickaxe, EquipSlot::Axe, EquipSlot::Sickle, EquipSlot::FishingRod, EquipSlot::HuntingBow,
        EquipSlot::Crowbar,
        EquipSlot::CargoHold,
        EquipSlot::GroundMountCosmetic, EquipSlot::Costume, EquipSlot::FlyingMountCosmetic,
        EquipSlot::AquaticMountCosmetic, EquipSlot::FishingLure, EquipSlot::PrimaryCosmetic,
        EquipSlot::SecondaryCosmetic, EquipSlot::RangedCosmetic, EquipSlot::RangedOffHandCosmetic,
        EquipSlot::CloakCosmetic, EquipSlot::CaravanCosmetic, EquipSlot::BoatCosmetic
    };
    std::set<uint8_t> declared_values;
    for (const auto slot : declared_slots) {
        assert(supported_slot(slot));
        declared_values.insert(static_cast<uint8_t>(slot));
    }
    assert(declared_values.size() == 43);

    // Verify supported_slot agrees exactly with the set of declared members over all 256 byte values.
    for (uint32_t val = 0; val <= 255; ++val) {
        const auto slot = static_cast<EquipSlot>(val);
        const bool expected = declared_values.contains(static_cast<uint8_t>(val));
        assert(supported_slot(slot) == expected);
    }

    // Verify boundary and gap values just outside declared slot ranges are unsupported.
    assert(!supported_slot(static_cast<EquipSlot>(0)));
    assert(!supported_slot(static_cast<EquipSlot>(22)));
    assert(!supported_slot(static_cast<EquipSlot>(27)));
    assert(!supported_slot(static_cast<EquipSlot>(28)));
    assert(!supported_slot(static_cast<EquipSlot>(30)));
    assert(!supported_slot(static_cast<EquipSlot>(34)));
    assert(!supported_slot(static_cast<EquipSlot>(36)));
    assert(!supported_slot(static_cast<EquipSlot>(37)));
    assert(!supported_slot(static_cast<EquipSlot>(39)));
    assert(!supported_slot(static_cast<EquipSlot>(69)));
    assert(!supported_slot(static_cast<EquipSlot>(82)));
    assert(!supported_slot(static_cast<EquipSlot>(255)));

    // Verify cosmetic slot identification across all 256 byte values.
    for (uint32_t val = 0; val <= 255; ++val) {
        const auto slot = static_cast<EquipSlot>(val);
        const bool expected = (val >= 70 && val <= 81 && val != 74);
        assert(is_cosmetic_slot(slot) == expected);
    }

    // Verify boundaries of cosmetic slot block 70..81 and the FishingLure 74 exception.
    assert(!is_cosmetic_slot(static_cast<EquipSlot>(69)));
    assert(is_cosmetic_slot(EquipSlot::GroundMountCosmetic));
    assert(is_cosmetic_slot(EquipSlot::Costume));
    assert(is_cosmetic_slot(EquipSlot::FlyingMountCosmetic));
    assert(is_cosmetic_slot(EquipSlot::AquaticMountCosmetic));
    assert(!is_cosmetic_slot(EquipSlot::FishingLure));
    assert(is_cosmetic_slot(EquipSlot::PrimaryCosmetic));
    assert(is_cosmetic_slot(EquipSlot::SecondaryCosmetic));
    assert(is_cosmetic_slot(EquipSlot::RangedCosmetic));
    assert(is_cosmetic_slot(EquipSlot::RangedOffHandCosmetic));
    assert(is_cosmetic_slot(EquipSlot::CloakCosmetic));
    assert(is_cosmetic_slot(EquipSlot::CaravanCosmetic));
    assert(is_cosmetic_slot(EquipSlot::BoatCosmetic));
    assert(!is_cosmetic_slot(static_cast<EquipSlot>(82)));

    // Verify cosmetic_of_weapon shifts each weapon slot by exactly 60 slots.
    assert(cosmetic_of_weapon(EquipSlot::Primary) == EquipSlot::PrimaryCosmetic);
    assert(cosmetic_of_weapon(EquipSlot::Secondary) == EquipSlot::SecondaryCosmetic);
    assert(cosmetic_of_weapon(EquipSlot::Ranged) == EquipSlot::RangedCosmetic);
    assert(cosmetic_of_weapon(EquipSlot::RangedOffHand) == EquipSlot::RangedOffHandCosmetic);
    assert(static_cast<uint8_t>(cosmetic_of_weapon(EquipSlot::Primary)) - static_cast<uint8_t>(EquipSlot::Primary) == 60);
    assert(static_cast<uint8_t>(cosmetic_of_weapon(EquipSlot::Secondary)) - static_cast<uint8_t>(EquipSlot::Secondary) == 60);
    assert(static_cast<uint8_t>(cosmetic_of_weapon(EquipSlot::Ranged)) - static_cast<uint8_t>(EquipSlot::Ranged) == 60);
    assert(static_cast<uint8_t>(cosmetic_of_weapon(EquipSlot::RangedOffHand)) - static_cast<uint8_t>(EquipSlot::RangedOffHand) == 60);

    // Verify resource bag slot predicate and array constants for ResourceBag 0..2.
    assert(is_resource_bag_slot(EquipSlot::ResourceBag));
    assert(is_resource_bag_slot(EquipSlot::ResourceBag1));
    assert(is_resource_bag_slot(EquipSlot::ResourceBag2));
    assert(!is_resource_bag_slot(EquipSlot::ToolBelt));
    assert(!is_resource_bag_slot(static_cast<EquipSlot>(22)));
    assert(!is_resource_bag_slot(EquipSlot::Pickaxe));
    assert(kResourceBagSlots.size() == 3);
    assert(kResourceBagSlots[0] == EquipSlot::ResourceBag);
    assert(kResourceBagSlots[1] == EquipSlot::ResourceBag1);
    assert(kResourceBagSlots[2] == EquipSlot::ResourceBag2);

    // Verify resource_bag_index maps slots to zero-based bag indices 0, 1, 2.
    assert(resource_bag_index(EquipSlot::ResourceBag) == 0);
    assert(resource_bag_index(EquipSlot::ResourceBag1) == 1);
    assert(resource_bag_index(EquipSlot::ResourceBag2) == 2);
    for (size_t i = 0; i < kResourceBagSlots.size(); ++i) {
        assert(resource_bag_index(kResourceBagSlots[i]) == static_cast<uint32_t>(i));
    }

    // Verify ItemVariant default initialization and three-way comparison ordering.
    const ItemVariant var_def;
    assert(var_def.item_id == 0);
    assert(var_def.variation_id == 0);
    const ItemVariant var_a{100, 1};
    const ItemVariant var_b{100, 1};
    const ItemVariant var_c{100, 2};
    const ItemVariant var_d{101, 0};
    assert(var_a == var_b);
    assert(var_a != var_c);
    assert(var_a < var_c);
    assert(var_a < var_d);
    assert(var_c < var_d);
    assert(var_d > var_a);
    assert(var_a <= var_b);
    assert(var_a >= var_b);

    // Verify ItemCreationState default fields and failure on uninitialized creation time.
    const ItemCreationState cs_def;
    assert(cs_def.quality == 0);
    assert(cs_def.durability == 0.0f);
    assert(cs_def.creation_time == 0);
    expect_throw([&]{ cs_def.validate(); });

    // Verify valid edge cases for ItemCreationState boundaries.
    const ItemCreationState cs_valid_min{0, 0.0f, 1};
    cs_valid_min.validate();
    const ItemCreationState cs_valid_max_qual{static_cast<uint32_t>(INT32_MAX), 100.0f, 1};
    cs_valid_max_qual.validate();
    const ItemCreationState cs_valid_max_time{1, 0.0f, (std::numeric_limits<uint64_t>::max)()};
    cs_valid_max_time.validate();

    // Verify ItemCreationState validation rejects quality, durability, and time violations.
    expect_throw([&]{ ItemCreationState{static_cast<uint32_t>(INT32_MAX) + 1, 0.0f, 1}.validate(); });
    expect_throw([&]{ ItemCreationState{(std::numeric_limits<uint32_t>::max)(), 0.0f, 1}.validate(); });
    expect_throw([&]{ ItemCreationState{0, (std::numeric_limits<float>::infinity)(), 1}.validate(); });
    expect_throw([&]{ ItemCreationState{0, (std::numeric_limits<float>::quiet_NaN)(), 1}.validate(); });
    expect_throw([&]{ ItemCreationState{0, -0.001f, 1}.validate(); });
    expect_throw([&]{ ItemCreationState{0, -(std::numeric_limits<float>::infinity)(), 1}.validate(); });
    expect_throw([&]{ ItemCreationState{0, 0.0f, 0}.validate(); });

    // Verify ItemCreationState equality comparison across all fields.
    const ItemCreationState cs_base{5, 50.0f, 1000};
    const ItemCreationState cs_same{5, 50.0f, 1000};
    const ItemCreationState cs_diff_q{6, 50.0f, 1000};
    const ItemCreationState cs_diff_d{5, 50.5f, 1000};
    const ItemCreationState cs_diff_t{5, 50.0f, 1001};
    assert(cs_base == cs_same);
    assert(cs_base != cs_diff_q);
    assert(cs_base != cs_diff_d);
    assert(cs_base != cs_diff_t);

    // Verify ItemInstance defaults and equality comparison across all fields.
    const ItemInstance inst_def;
    assert(inst_def.id.empty());
    assert((inst_def.variant == ItemVariant{0, 0}));
    assert(!inst_def.creation.has_value());
    assert(inst_def.quantity == 1);
    const ItemInstance inst_a{"a", {10, 0}, cs_base, 5};
    const ItemInstance inst_same{"a", {10, 0}, cs_base, 5};
    const ItemInstance inst_diff_id{"b", {10, 0}, cs_base, 5};
    const ItemInstance inst_diff_var{"a", {11, 0}, cs_base, 5};
    const ItemInstance inst_diff_creat{"a", {10, 0}, std::nullopt, 5};
    const ItemInstance inst_diff_qty{"a", {10, 0}, cs_base, 6};
    assert(inst_a == inst_same);
    assert(inst_a != inst_diff_id);
    assert(inst_a != inst_diff_var);
    assert(inst_a != inst_diff_creat);
    assert(inst_a != inst_diff_qty);

    // Verify Container factory methods, invalid slot refusal, and equality rules.
    const Container cont_bp = Container::backpack();
    assert(cont_bp.kind == ContainerKind::Backpack);
    assert(cont_bp.bag == EquipSlot::ResourceBag);
    const Container cont_rb0 = Container::resource_bag(EquipSlot::ResourceBag);
    assert(cont_rb0.kind == ContainerKind::ResourceBag);
    assert(cont_rb0.bag == EquipSlot::ResourceBag);
    const Container cont_rb1 = Container::resource_bag(EquipSlot::ResourceBag1);
    assert(cont_rb1.bag == EquipSlot::ResourceBag1);
    const Container cont_rb2 = Container::resource_bag(EquipSlot::ResourceBag2);
    assert(cont_rb2.bag == EquipSlot::ResourceBag2);
    expect_throw([]{ Container::resource_bag(EquipSlot::Helmet); });
    expect_throw([]{ Container::resource_bag(EquipSlot::ToolBelt); });
    expect_throw([]{ Container::resource_bag(static_cast<EquipSlot>(22)); });
    expect_throw([]{ Container::resource_bag(EquipSlot::Pickaxe); });
    const Container cont_bp_alt{ContainerKind::Backpack, EquipSlot::ResourceBag1};
    assert(cont_bp == cont_bp_alt);
    assert(cont_bp != cont_rb0);
    assert(cont_rb0 != cont_rb1);
    assert((cont_rb0 == Container{ContainerKind::ResourceBag, EquipSlot::ResourceBag}));

    // Verify StartingEquipmentCatalog constructor rejection of invalid configurations.
    expect_throw([]{ StartingEquipmentCatalog(std::map<std::string, std::vector<StartingItem>>{}); });
    expect_throw([]{ StartingEquipmentCatalog({{"", {{EquipSlot::Helmet, {10, 0}}}}}); });
    expect_throw([]{ StartingEquipmentCatalog({{"Fighter", std::vector<StartingItem>{}}}); });
    expect_throw([]{ StartingEquipmentCatalog({{"Fighter", {{static_cast<EquipSlot>(0), {10, 0}}}}}); });
    expect_throw([]{ StartingEquipmentCatalog({{"Fighter", {{static_cast<EquipSlot>(22), {10, 0}}}}}); });
    expect_throw([]{ StartingEquipmentCatalog({{"Fighter", {{EquipSlot::Helmet, {0, 0}}}}}); });
    expect_throw([]{ StartingEquipmentCatalog({{"Fighter", {{EquipSlot::Helmet, {10, 0}}, {EquipSlot::Helmet, {11, 0}}}}}); });

    // Verify StartingEquipmentCatalog query methods for classes, items, and extra slots.
    StartingEquipmentCatalog cat({{"Fighter", {{EquipSlot::Chest, {100, 0}}, {EquipSlot::Primary, {101, 0}}}}});
    const auto& fighter_items = cat.for_class("Fighter");
    assert(fighter_items.size() == 2);
    assert(fighter_items[0].slot == EquipSlot::Chest && fighter_items[0].variant.item_id == 100);
    assert(fighter_items[1].slot == EquipSlot::Primary && fighter_items[1].variant.item_id == 101);
    expect_throw([&]{ cat.for_class("Mage"); });

    // Verify StartingEquipmentCatalog extra equipment allowance rules and validation.
    expect_throw([&]{ cat.allow({0, 0}, EquipSlot::Helmet); });
    expect_throw([&]{ cat.allow({200, 0}, static_cast<EquipSlot>(0)); });
    expect_throw([&]{ cat.allow({200, 0}, static_cast<EquipSlot>(22)); });
    cat.allow({200, 0}, EquipSlot::Helmet);
    expect_throw([&]{ cat.allow_item({0, 0}); });
    cat.allow_item({300, 0});

    // Verify StartingEquipmentCatalog permits and known item logic across categories.
    expect_throw([&]{ cat.permits("Mage", {100, 0}, EquipSlot::Chest); });
    assert(cat.permits("Fighter", {100, 0}, EquipSlot::Chest));
    assert(!cat.permits("Fighter", {100, 0}, EquipSlot::Legs));
    assert(!cat.permits("Fighter", {999, 0}, EquipSlot::Chest));
    assert(cat.permits("Fighter", {200, 0}, EquipSlot::Helmet));
    assert(!cat.permits("Fighter", {200, 0}, EquipSlot::Chest));
    assert(!cat.permits("Fighter", {300, 0}, EquipSlot::Helmet));
    assert(!cat.permits("Fighter", {999, 0}, EquipSlot::Helmet));
    assert(cat.known({100, 0}));
    assert(cat.known({101, 0}));
    assert(cat.known({200, 0}));
    assert(cat.known({300, 0}));
    assert(!cat.known({999, 0}));
    assert(!cat.known({0, 0}));

    // Verify InventorySnapshot first_free_backpack_slot and fullness detection.
    InventorySnapshot snap;
    snap.backpack_capacity = 3;
    assert(snap.first_free_backpack_slot() == 0);
    assert(snap.first_free_backpack_slot(1) == 1);
    assert(snap.first_free_backpack_slot(2) == 2);
    expect_throw([&]{ snap.first_free_backpack_slot(3); });
    snap.backpack[0] = ItemInstance{make_id(1), {100, 0}, std::nullopt, 1};
    snap.backpack[2] = ItemInstance{make_id(2), {100, 0}, std::nullopt, 1};
    assert(snap.first_free_backpack_slot(0) == 1);
    assert(snap.first_free_backpack_slot(1) == 1);
    expect_throw([&]{ snap.first_free_backpack_slot(2); });
    snap.backpack[1] = ItemInstance{make_id(3), {100, 0}, std::nullopt, 1};
    expect_throw([&]{ snap.first_free_backpack_slot(0); });

    // Verify InventorySnapshot resource bag inspection methods.
    InventorySnapshot bag_snap;
    assert(!bag_snap.has_resource_bag(EquipSlot::ResourceBag));
    assert(bag_snap.resource_bag(EquipSlot::ResourceBag).empty());
    assert(bag_snap.resource_bag_empty(EquipSlot::ResourceBag));
    bag_snap.equipment[EquipSlot::ResourceBag] = ItemInstance{make_id(10), {500, 0}, std::nullopt, 1};
    assert(bag_snap.has_resource_bag(EquipSlot::ResourceBag));
    assert(bag_snap.resource_bag_empty(EquipSlot::ResourceBag));
    bag_snap.resource_bags[EquipSlot::ResourceBag][0] = ItemInstance{make_id(11), {300, 0}, std::nullopt, 5};
    assert(!bag_snap.resource_bag_empty(EquipSlot::ResourceBag));
    assert(bag_snap.resource_bag(EquipSlot::ResourceBag).size() == 1);
    assert(bag_snap.resource_bag(EquipSlot::ResourceBag).at(0).id == make_id(11));
    assert(!bag_snap.has_resource_bag(EquipSlot::ResourceBag1));
    assert(bag_snap.resource_bag_empty(EquipSlot::ResourceBag1));

    // Verify CharacterInventory constructor arguments validation and initial state.
    expect_throw([]{ CharacterInventory("", "Fighter", 10); });
    expect_throw([]{ CharacterInventory("hero", "", 10); });
    expect_throw([]{ CharacterInventory("hero", "Fighter", 0); });
    CharacterInventory inv("hero", "Fighter", 10);
    auto inv_state = inv.snapshot();
    assert(inv_state.owner_id == "hero");
    assert(inv_state.class_name == "Fighter");
    assert(inv_state.backpack_capacity == 10);
    assert(inv_state.revision == 0);
    assert(!inv_state.starting_equipment_granted);
    assert(inv_state.backpack.empty());
    assert(inv_state.equipment.empty());
    assert(inv_state.resource_bags.empty());

    // Verify grant_starting_equipment populates equipment, advances revision, and is idempotent.
    uint64_t serial = 1;
    auto alloc_id = [&]{ return make_id(serial++); };
    assert(inv.grant_starting_equipment(cat, alloc_id));
    inv_state = inv.snapshot();
    assert(inv_state.starting_equipment_granted);
    assert(inv_state.revision == 1);
    assert(inv_state.equipment.size() == 2);
    assert(inv_state.equipment.at(EquipSlot::Chest).variant.item_id == 100);
    assert(inv_state.equipment.at(EquipSlot::Primary).variant.item_id == 101);
    assert(inv_state.equipment.at(EquipSlot::Chest).id == make_id(1));
    assert(inv_state.equipment.at(EquipSlot::Primary).id == make_id(2));
    assert(!inv.grant_starting_equipment(cat, alloc_id));
    assert(inv.snapshot().revision == 1);

    // Verify grant_item rejects missing creation, unknown items, invalid slots, and bad instances.
    const ItemCreationState valid_cs{0, 100.0f, 1000};
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(10), {200, 0}, std::nullopt, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(10), {999, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 10, ItemInstance{make_id(10), {200, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(10), {200, 0}, valid_cs, 0}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(10), {200, 0}, valid_cs, static_cast<uint32_t>(INT32_MAX) + 1}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{"short_id", {200, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(0), {200, 0}, valid_cs, 1}); });
    std::string non_hex_id = make_id(10); non_hex_id[0] = 'z';
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{non_hex_id, {200, 0}, valid_cs, 1}); });
    std::string upper_hex_id = make_id(10); upper_hex_id[0] = 'A';
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{upper_hex_id, {200, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(1), {200, 0}, valid_cs, 1}); });

    // Verify successful grant_item and occupied slot refusal.
    const ItemInstance helmet_item{make_id(10), {200, 0}, valid_cs, 1};
    inv.grant_item(cat, 0, helmet_item);
    assert(inv.snapshot().revision == 2);
    assert(inv.snapshot().backpack.at(0).id == make_id(10));
    expect_throw([&]{ inv.grant_item(cat, 0, ItemInstance{make_id(12), {200, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 1, ItemInstance{make_id(10), {200, 0}, valid_cs, 1}); });

    // Verify move_backpack_item validates source, destination capacity, and slot occupancy.
    inv.grant_item(cat, 1, ItemInstance{make_id(13), {200, 0}, valid_cs, 1});
    expect_throw([&]{ inv.move_backpack_item(4, 2, make_id(10)); });
    expect_throw([&]{ inv.move_backpack_item(0, 2, make_id(99)); });
    expect_throw([&]{ inv.move_backpack_item(0, 10, make_id(10)); });
    expect_throw([&]{ inv.move_backpack_item(0, 1, make_id(10)); });
    inv.move_backpack_item(0, 2, make_id(10));
    assert(!inv.snapshot().backpack.contains(0));
    assert(inv.snapshot().backpack.at(2).id == make_id(10));

    // Verify equip_item and unequip_item transition items between backpack and equipment.
    expect_throw([&]{ inv.equip_item(cat, 0, EquipSlot::Helmet, make_id(10)); });
    expect_throw([&]{ inv.equip_item(cat, 2, EquipSlot::Helmet, make_id(99)); });
    expect_throw([&]{ inv.equip_item(cat, 2, EquipSlot::Chest, make_id(10)); });
    expect_throw([&]{ inv.equip_item(cat, 2, EquipSlot::Legs, make_id(10)); });
    inv.equip_item(cat, 2, EquipSlot::Helmet, make_id(10));
    assert(inv.snapshot().equipment.at(EquipSlot::Helmet).id == make_id(10));
    assert(!inv.snapshot().backpack.contains(2));
    expect_throw([&]{ inv.unequip_item(EquipSlot::Legs, 0, make_id(10)); });
    expect_throw([&]{ inv.unequip_item(EquipSlot::Helmet, 0, make_id(99)); });
    expect_throw([&]{ inv.unequip_item(EquipSlot::Helmet, 10, make_id(10)); });
    expect_throw([&]{ inv.unequip_item(EquipSlot::Helmet, 1, make_id(10)); });
    inv.unequip_item(EquipSlot::Helmet, 0, make_id(10));
    assert(!inv.snapshot().equipment.contains(EquipSlot::Helmet));
    assert(inv.snapshot().backpack.at(0).id == make_id(10));

    // Verify swap_equipped exchanges backpack item with equipped gear.
    cat.allow({102, 0}, EquipSlot::Chest);
    inv.grant_item(cat, 3, ItemInstance{make_id(20), {102, 0}, valid_cs, 1});
    expect_throw([&]{ inv.swap_equipped(cat, 4, EquipSlot::Chest, make_id(20)); });
    expect_throw([&]{ inv.swap_equipped(cat, 3, EquipSlot::Chest, make_id(99)); });
    expect_throw([&]{ inv.swap_equipped(cat, 3, EquipSlot::Helmet, make_id(20)); });
    expect_throw([&]{ inv.swap_equipped(cat, 0, EquipSlot::Chest, make_id(10)); });
    inv.swap_equipped(cat, 3, EquipSlot::Chest, make_id(20));
    assert(inv.snapshot().equipment.at(EquipSlot::Chest).id == make_id(20));
    assert(inv.snapshot().backpack.at(3).id == make_id(1));

    // Verify grant_bag_item requires worn bag and adheres to capacity and slot rules.
    cat.allow({500, 0}, EquipSlot::ResourceBag);
    inv.grant_item(cat, 4, ItemInstance{make_id(30), {500, 0}, valid_cs, 1});
    inv.equip_item(cat, 4, EquipSlot::ResourceBag, make_id(30));
    assert(inv.snapshot().has_resource_bag(EquipSlot::ResourceBag));
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag, 0, 5, ItemInstance{make_id(40), {300, 0}, std::nullopt, 1}); });
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag, 0, 5, ItemInstance{make_id(40), {999, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag1, 0, 5, ItemInstance{make_id(40), {300, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag, 5, 5, ItemInstance{make_id(40), {300, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag, 0, 0, ItemInstance{make_id(40), {300, 0}, valid_cs, 1}); });
    inv.grant_bag_item(cat, EquipSlot::ResourceBag, 0, 5, ItemInstance{make_id(40), {300, 0}, valid_cs, 1});
    assert(!inv.snapshot().resource_bag_empty(EquipSlot::ResourceBag));
    assert(inv.snapshot().resource_bag(EquipSlot::ResourceBag).at(0).id == make_id(40));
    expect_throw([&]{ inv.grant_bag_item(cat, EquipSlot::ResourceBag, 0, 5, ItemInstance{make_id(41), {300, 0}, valid_cs, 1}); });
    expect_throw([&]{ inv.grant_item(cat, 2, ItemInstance{make_id(40), {200, 0}, valid_cs, 1}); });

    // Verify non-empty resource bag prevents unequip, swap, and removal.
    expect_throw([&]{ inv.unequip_item(EquipSlot::ResourceBag, 5, make_id(30)); });
    cat.allow({501, 0}, EquipSlot::ResourceBag);
    inv.grant_item(cat, 5, ItemInstance{make_id(31), {501, 0}, valid_cs, 1});
    expect_throw([&]{ inv.swap_equipped(cat, 5, EquipSlot::ResourceBag, make_id(31)); });
    expect_throw([&]{ inv.remove_item(make_id(30)); });

    // Verify moving items between backpack and worn resource bag, and intra-bag moves.
    expect_throw([&]{ inv.move_to_resource_bag(EquipSlot::ResourceBag, 9, 1, 5, make_id(31)); });
    expect_throw([&]{ inv.move_to_resource_bag(EquipSlot::ResourceBag, 5, 5, 5, make_id(31)); });
    expect_throw([&]{ inv.move_to_resource_bag(EquipSlot::ResourceBag, 5, 0, 5, make_id(31)); });
    inv.move_to_resource_bag(EquipSlot::ResourceBag, 5, 1, 5, make_id(31));
    assert(inv.snapshot().resource_bag(EquipSlot::ResourceBag).at(1).id == make_id(31));
    assert(!inv.snapshot().backpack.contains(5));

    expect_throw([&]{ inv.move_resource_bag_item(EquipSlot::ResourceBag, 2, EquipSlot::ResourceBag, 3, 5, make_id(31)); });
    expect_throw([&]{ inv.move_resource_bag_item(EquipSlot::ResourceBag, 1, EquipSlot::ResourceBag, 5, 5, make_id(31)); });
    expect_throw([&]{ inv.move_resource_bag_item(EquipSlot::ResourceBag, 1, EquipSlot::ResourceBag, 0, 5, make_id(31)); });
    inv.move_resource_bag_item(EquipSlot::ResourceBag, 1, EquipSlot::ResourceBag, 2, 5, make_id(31));
    assert(!inv.snapshot().resource_bag(EquipSlot::ResourceBag).contains(1));
    assert(inv.snapshot().resource_bag(EquipSlot::ResourceBag).at(2).id == make_id(31));

    expect_throw([&]{ inv.move_from_resource_bag(EquipSlot::ResourceBag, 1, 5, make_id(31)); });
    expect_throw([&]{ inv.move_from_resource_bag(EquipSlot::ResourceBag, 2, 10, make_id(31)); });
    expect_throw([&]{ inv.move_from_resource_bag(EquipSlot::ResourceBag, 2, 0, make_id(31)); });
    inv.move_from_resource_bag(EquipSlot::ResourceBag, 2, 5, make_id(31));
    assert(inv.snapshot().backpack.at(5).id == make_id(31));
    assert(!inv.snapshot().resource_bag(EquipSlot::ResourceBag).contains(2));

    // Verify swap_items handles backpack and bag swapping and rejects self-swap.
    expect_throw([&]{ inv.swap_items(Container::backpack(), 0, make_id(10), Container::backpack(), 0, make_id(10)); });
    expect_throw([&]{ inv.swap_items(Container::backpack(), 0, make_id(10), Container::backpack(), 6, "none"); });
    inv.swap_items(Container::backpack(), 0, make_id(10), Container::backpack(), 5, make_id(31));
    assert(inv.snapshot().backpack.at(0).id == make_id(31));
    assert(inv.snapshot().backpack.at(5).id == make_id(10));
    inv.swap_items(Container::backpack(), 5, make_id(10), Container::resource_bag(EquipSlot::ResourceBag), 0, make_id(40));
    assert(inv.snapshot().backpack.at(5).id == make_id(40));
    assert(inv.snapshot().resource_bag(EquipSlot::ResourceBag).at(0).id == make_id(10));

    // Verify same_stack: same variant, same rarity tier, same enchantment. Exact quality need not match.
    const ItemInstance st1{make_id(50), {300, 0}, ItemCreationState{2, 10.0f, 100}, 5};
    const ItemInstance st2{make_id(51), {300, 0}, ItemCreationState{2, 20.0f, 200}, 3};
    const ItemInstance st_diff_var{make_id(52), {301, 0}, ItemCreationState{2, 20.0f, 200}, 3};
    const ItemInstance st_same_tier{make_id(56), {300, 0}, ItemCreationState{4, 20.0f, 200}, 3};
    const ItemInstance st_diff_qual{make_id(53), {300, 0}, ItemCreationState{6, 20.0f, 200}, 3};
    const ItemInstance st_no_creat{make_id(54), {300, 0}, std::nullopt, 3};
    const ItemInstance st_zero_qual{make_id(55), {300, 0}, ItemCreationState{0, 20.0f, 200}, 3};
    ItemInstance st_diff_ench = st2;
    st_diff_ench.enchantment = 1;
    assert(CharacterInventory::same_stack(st1, st2));
    assert(CharacterInventory::same_stack(st1, st_same_tier)); // quality 2 and 4, one tier
    assert(!CharacterInventory::same_stack(st1, st_diff_var));
    assert(!CharacterInventory::same_stack(st1, st_diff_qual)); // quality 6 is the next tier
    assert(!CharacterInventory::same_stack(st1, st_diff_ench));
    assert(CharacterInventory::same_stack(st_no_creat, st_zero_qual));
    // Custom data tells stacks apart: a marked item never folds into a plain one or another mark.
    ItemInstance st_marked = st1, st_marked_b = st2, st_marked_other = st2;
    st_marked.custom_data = {{0, "Project Arise"}};
    st_marked_b.custom_data = {{0, "Project Arise"}};
    st_marked_other.custom_data = {{0, "Other"}};
    assert(!CharacterInventory::same_stack(st1, st_marked));
    assert(!CharacterInventory::same_stack(st_marked, st_marked_other));
    assert(CharacterInventory::same_stack(st_marked, st_marked_b));

    // Verify add_to_stack enforces capacity bounds and increases quantity.
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 6, 1, make_id(40), 10); });
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 5, 1, make_id(99), 10); });
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 5, 0, make_id(40), 10); });
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 5, 1, make_id(40), 0); });
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 5, 10, make_id(40), 10); });
    inv.add_to_stack(Container::backpack(), 5, 9, make_id(40), 10);
    assert(inv.snapshot().backpack.at(5).quantity == 10);

    // Verify split_stack produces a new item instance with exact quantities.
    expect_throw([&]{ inv.split_stack(Container::backpack(), 5, 3, make_id(60), Container::backpack(), 6, 10, make_id(99)); });
    expect_throw([&]{ inv.split_stack(Container::backpack(), 5, 0, make_id(60), Container::backpack(), 6, 10, make_id(40)); });
    expect_throw([&]{ inv.split_stack(Container::backpack(), 5, 10, make_id(60), Container::backpack(), 6, 10, make_id(40)); });
    expect_throw([&]{ inv.split_stack(Container::backpack(), 5, 4, make_id(60), Container::backpack(), 0, 10, make_id(40)); });
    expect_throw([&]{ inv.split_stack(Container::backpack(), 5, 4, make_id(60), Container::backpack(), 10, 10, make_id(40)); });
    inv.split_stack(Container::backpack(), 5, 4, make_id(60), Container::backpack(), 6, 10, make_id(40));
    assert(inv.snapshot().backpack.at(5).quantity == 6);
    assert(inv.snapshot().backpack.at(6).quantity == 4);
    assert(inv.snapshot().backpack.at(6).id == make_id(60));
    assert(inv.snapshot().backpack.at(6).variant == inv.snapshot().backpack.at(5).variant);

    // Verify transfer_quantity moves exact counts between existing matching stacks.
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 6, 2, make_id(99), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 5, 2, make_id(40), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 0, 2, make_id(40), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 6, 0, make_id(40), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 6, 6, make_id(40), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 6, 5, make_id(40), 8); });
    inv.transfer_quantity(Container::backpack(), 5, Container::backpack(), 6, 2, make_id(40), 10);
    assert(inv.snapshot().backpack.at(5).quantity == 4);
    assert(inv.snapshot().backpack.at(6).quantity == 6);

    // Verify merge_stacks consolidates two stacks and removes the source stack.
    expect_throw([&]{ inv.merge_stacks(Container::backpack(), 5, Container::backpack(), 6, make_id(99), 10); });
    expect_throw([&]{ inv.merge_stacks(Container::backpack(), 5, Container::backpack(), 5, make_id(40), 10); });
    expect_throw([&]{ inv.merge_stacks(Container::backpack(), 5, Container::backpack(), 0, make_id(40), 10); });
    expect_throw([&]{ inv.merge_stacks(Container::backpack(), 5, Container::backpack(), 6, make_id(40), 9); });
    inv.merge_stacks(Container::backpack(), 5, Container::backpack(), 6, make_id(40), 10);
    assert(!inv.snapshot().backpack.contains(5));
    assert(inv.snapshot().backpack.at(6).quantity == 10);

    // Verify initialize_item initializes uninitialized items, is idempotent, and forbids rerolls.
    assert(!inv.snapshot().equipment.at(EquipSlot::Primary).creation.has_value());
    expect_throw([&]{ inv.initialize_item(make_id(2), ItemCreationState{0, -1.0f, 100}); });
    expect_throw([&]{ inv.initialize_item(make_id(999), ItemCreationState{1, 100.0f, 500}); });
    const ItemCreationState init_cs{1, 100.0f, 500};
    assert(inv.initialize_item(make_id(2), init_cs));
    assert(inv.snapshot().equipment.at(EquipSlot::Primary).creation.has_value());
    assert(*inv.snapshot().equipment.at(EquipSlot::Primary).creation == init_cs);
    assert(!inv.initialize_item(make_id(2), init_cs));
    expect_throw([&]{ inv.initialize_item(make_id(2), ItemCreationState{2, 100.0f, 500}); });

    // Verify remove_item removes from backpack, bag, and equipment, pruning empty containers.
    expect_throw([&]{ inv.remove_item(make_id(999)); });
    inv.remove_item(make_id(60));
    assert(!inv.snapshot().backpack.contains(6));
    inv.remove_item(make_id(10));
    assert(inv.snapshot().resource_bag_empty(EquipSlot::ResourceBag));
    assert(inv.snapshot().resource_bags.empty());
    inv.remove_item(make_id(30));
    assert(!inv.snapshot().equipment.contains(EquipSlot::ResourceBag));

    // Verify take_quantity takes from the backpack, the quest storage and the worn bags, and only from them.
    check_take_quantity();
    // Verify take_carried, the take that take_quantity applies to its copy, on snapshots of its own.
    check_take_carried();

    // Verify restore rejects snapshots with mismatched identity, rule markers, or invalid items.
    const auto base_snap = inv.snapshot();
    auto bad_owner = base_snap; bad_owner.owner_id = "other";
    expect_throw([&]{ inv.restore(cat, bad_owner); });
    auto bad_class = base_snap; bad_class.class_name = "Mage";
    expect_throw([&]{ inv.restore(cat, bad_class); });
    auto bad_cap = base_snap; bad_cap.backpack_capacity = 99;
    expect_throw([&]{ inv.restore(cat, bad_cap); });
    auto bad_grant = base_snap; bad_grant.starting_equipment_granted = false;
    expect_throw([&]{ inv.restore(cat, bad_grant); });
    auto bad_bp_slot = base_snap;
    bad_bp_slot.backpack[15] = ItemInstance{make_id(70), {200, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_bp_slot); });
    auto bad_bp_unk = base_snap;
    bad_bp_unk.backpack[7] = ItemInstance{make_id(71), {999, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_bp_unk); });
    auto bad_eq_perm = base_snap;
    bad_eq_perm.equipment[EquipSlot::Legs] = ItemInstance{make_id(72), {200, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_eq_perm); });
    auto bad_bag_slot = base_snap;
    bad_bag_slot.resource_bags[EquipSlot::Helmet][0] = ItemInstance{make_id(73), {300, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_bag_slot); });
    auto bad_bag_unworn = base_snap;
    bad_bag_unworn.resource_bags[EquipSlot::ResourceBag][0] = ItemInstance{make_id(74), {300, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_bag_unworn); });
    auto bad_bag_unk = base_snap;
    bad_bag_unk.equipment[EquipSlot::ResourceBag] = ItemInstance{make_id(75), {500, 0}, valid_cs, 1};
    bad_bag_unk.resource_bags[EquipSlot::ResourceBag][0] = ItemInstance{make_id(76), {999, 0}, valid_cs, 1};
    expect_throw([&]{ inv.restore(cat, bad_bag_unk); });

    // Verify valid restore restores snapshot exactly.
    inv.restore(cat, base_snap);
    assert(inv.snapshot() == base_snap);

    // A stack already over its limit (restore does not check limits) takes nothing more: max_stack - quantity must not wrap.
    auto over_snap = base_snap;
    over_snap.backpack[8] = ItemInstance{make_id(80), {200, 0}, valid_cs, 15};
    over_snap.backpack[9] = ItemInstance{make_id(81), {200, 0}, valid_cs, 3};
    inv.restore(cat, over_snap);
    expect_throw([&]{ inv.add_to_stack(Container::backpack(), 8, 1, make_id(80), 10); });
    expect_throw([&]{ inv.merge_stacks(Container::backpack(), 9, Container::backpack(), 8, make_id(81), 10); });
    expect_throw([&]{ inv.transfer_quantity(Container::backpack(), 9, Container::backpack(), 8, 1, make_id(81), 10); });
    assert(inv.snapshot().backpack.at(8).quantity == 15 && inv.snapshot().backpack.at(9).quantity == 3);
    inv.restore(cat, base_snap);

    // Verify publish overflow check when snapshot revision reaches UINT64_MAX.
    auto max_rev_snap = inv.snapshot();
    max_rev_snap.revision = (std::numeric_limits<uint64_t>::max)();
    inv.restore(cat, max_rev_snap);
    expect_throw<std::overflow_error>([&]{ inv.remove_item(make_id(2)); });

    std::cout << "test_inventory_slots passed\n";
    return 0;
}
