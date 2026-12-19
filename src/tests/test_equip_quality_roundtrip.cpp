// An item's quality, and so its rarity, survives every move between the backpack and the equipment slots.
// Patch-parity check "items incorrectly becoming Rare after unequipping": for each of the six rarities, an item is
// granted to the backpack (or made as starter gear), equipped, unequipped, swapped and replaced, and after each
// step (a) the instance's creation state is exactly what it was, (b) a relog -- a new InventorySession over what the
// repository stored -- reads the same instance, (c) the Add/Remove storage events the client is told carry that
// quality, and (d) the FItemInstance wire form (what the client's tooltip is built from) decodes to the same quality.
// Needs no database and no data file; the Postgres row path (inventory_repository.h add_json_item/read_item) is covered by
// the manual steps in the task's manual-test-steps.md.
#include "items/inventory_session.h"
#include "items/item_rarity.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/storage_event_replies.h"
#include <cstdint>
#include <memory>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace aoc::items;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::ItemInstanceCodec;
using aoc::protocol::emit::StorageEventReplies;

namespace {

struct FakeRepository final : public IInventoryRepository {
    std::optional<InventorySnapshot> state;
    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        if (state && state->owner_id == owner) return state;
        return std::nullopt;
    }
    void save(const InventorySnapshot& snapshot) override { state = snapshot; }
};

int failures = 0;
void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "test_equip_quality_roundtrip: FAILED: " << what << "\n";
    ++failures;
}

// Every item anywhere in the snapshot, by instance id.
std::map<std::string, ItemInstance> all_items(const InventorySnapshot& s) {
    std::map<std::string, ItemInstance> out;
    for (const auto& [slot, item] : s.backpack) out.emplace(item.id, item);
    for (const auto& [slot, item] : s.equipment) out.emplace(item.id, item);
    for (const auto& [slot, item] : s.quest) out.emplace(item.id, item);
    for (const auto& [bag, cells] : s.resource_bags)
        for (const auto& [slot, item] : cells) out.emplace(item.id, item);
    return out;
}

}  // namespace

int run() {
    // Floor, mid-band and top qualities of each rarity (items/item_rarity.h floors 1, 6, 16, 31, 51, 71).
    const std::vector<uint32_t> qualities{1, 3, 6, 12, 16, 25, 31, 40, 51, 60, 71, 90, 100};

    std::map<std::string, std::vector<StartingItem>> starter{
        {"Fighter", {StartingItem{EquipSlot::Feet, ItemVariant{0x1001, 0}}}}};
    StartingEquipmentCatalog catalog(starter);
    const ItemVariant chest_a{0x4001, 0}, chest_b{0x4002, 0}, hands{0x4003, 0};
    catalog.allow(ItemVariant{0x1001, 0}, EquipSlot::Feet);
    catalog.allow(chest_a, EquipSlot::Chest);
    catalog.allow(chest_b, EquipSlot::Chest);
    catalog.allow(hands, EquipSlot::Hands);
    catalog.allow_item(chest_a); catalog.allow_item(chest_b); catalog.allow_item(hands);

    uint64_t serial = 0;
    const auto make_id = [&] {
        std::ostringstream out;
        out << std::hex << std::setfill('0') << std::setw(32) << ++serial;
        return out.str();
    };
    const auto make = [&](ItemVariant v, uint32_t quality, float durability, uint64_t time) {
        ItemInstance i;
        i.id = make_id();
        i.variant = v;
        i.creation = ItemCreationState{quality, durability, time};
        return i;
    };

    const StorageEventReplies replies(StorageEventReplies::Bindings{
        FIntrepidNetworkGUID{100, 0, 0}, FIntrepidNetworkGUID{101, 0, 0},
        {FIntrepidNetworkGUID{102, 0, 0}, FIntrepidNetworkGUID{103, 0, 0}, FIntrepidNetworkGUID{104, 0, 0}}});
    const std::string client(32, 'b');

    for (const auto quality : qualities) {
        const auto label = "quality " + std::to_string(quality) + " (tier " + std::to_string(rarity_tier_of_quality(quality)) + ")";
        FakeRepository repo;
        auto session = std::make_unique<InventorySession>(catalog, repo, "hero", "Fighter", 12);

        const ItemInstance original = make(chest_a, quality, 80.0f, 1234);
        const ItemInstance other = make(chest_b, quality == 100 ? 1u : 100u, 50.0f, 99);
        const ItemInstance glove = make(hands, quality, 10.0f, 77);
        const std::string id = original.id;

        // After every step the instance is whole wherever it is, the same after a relog, and the wire form agrees.
        const auto verify_item = [&](const ItemInstance& original, const std::string& id, const std::string& step) {
            const auto items = all_items(session->snapshot());
            const auto found = items.find(id);
            check(found != items.end(), label + " / " + step + ": item is somewhere");
            if (found == items.end()) return;
            check(found->second == original, label + " / " + step + ": instance unchanged");
            const bool has_quality = found->second.creation.has_value();
            check(has_quality && found->second.creation->quality == quality, label + " / " + step + ": quality");
            check(has_quality && rarity_tier_of_quality(found->second.creation->quality) == rarity_tier_of_quality(quality),
                  label + " / " + step + ": rarity tier");
            InventorySession relogged(catalog, repo, "hero", "Fighter", 12);   // a relog: what the repository stored
            const auto after = all_items(relogged.snapshot());
            check(after.count(id) && after.at(id) == original, label + " / " + step + ": same after relog");
            const auto wire = ItemInstanceCodec::from_owned(found->second);
            check(wire.quality == quality, label + " / " + step + ": wire quality");
            const auto bits = ItemInstanceCodec::encode_plain(wire);
            size_t pos = 0;
            const auto decoded = ItemInstanceCodec::decode_plain(bits.data(), bits.bit_pos(), pos);
            check(decoded && decoded->quality == quality, label + " / " + step + ": quality survives encode/decode");
        };
        const auto verify = [&](const std::string& step) { verify_item(original, id, step); };
        // The events the client is told for a change carry the same quality.
        const auto verify_events = [&](const InventorySnapshot& before, const std::string& step) {
            const auto events = replies.events(before, session->snapshot(), client);
            bool seen = false;
            for (const auto& e : events) {
                if (!e.item || e.item->instance.id != id) continue;
                seen = true;
                check(e.item->quality == quality, label + " / " + step + ": storage event quality");
            }
            check(seen, label + " / " + step + ": storage event names the item");
        };

        // Starter gear: made with this quality by the starting-equipment policy, worn from the first login.
        check(session->grant_starting_equipment(make_id, [&](ItemVariant) { return ItemCreationState{quality, 100.0f, 500}; }),
              label + " / starter gear granted");
        const ItemInstance starter_boots = session->snapshot().equipment.at(EquipSlot::Feet);
        check(starter_boots.creation && starter_boots.creation->quality == quality, label + " / starter gear made with the quality");
        const auto verify_starter = [&](const std::string& step) { verify_item(starter_boots, starter_boots.id, "starter boots " + step); };
        verify_starter("worn at creation");
        session->unequip_item(EquipSlot::Feet, 7, starter_boots.id);
        verify_starter("unequipped");
        session->equip_item(7, EquipSlot::Feet, starter_boots.id);
        verify_starter("re-equipped");
        session->unequip_item(EquipSlot::Feet, 7, starter_boots.id);
        verify_starter("unequipped again");

        session->grant_item(0, original);
        verify("granted");

        auto before = session->snapshot();
        session->equip_item(0, EquipSlot::Chest, id);
        verify("equipped");
        verify_events(before, "equip event");

        before = session->snapshot();
        session->unequip_item(EquipSlot::Chest, 5, id);
        verify("unequipped");
        verify_events(before, "unequip event");

        for (int i = 0; i < 3; ++i) {   // a player swapping gear back and forth
            session->equip_item(5, EquipSlot::Chest, id);
            session->unequip_item(EquipSlot::Chest, 5, id);
        }
        verify("three more round trips");

        // Worn, then pushed out by another chest piece (swap), then back in and out again.
        session->grant_item(1, other);
        session->equip_item(5, EquipSlot::Chest, id);
        before = session->snapshot();
        session->swap_equipped(1, EquipSlot::Chest, other.id);   // `original` lands in backpack slot 1
        verify("swapped out");
        verify_events(before, "swap event");
        session->swap_equipped(1, EquipSlot::Chest, id);
        session->swap_equipped(1, EquipSlot::Chest, other.id);
        verify("swapped out again");

        // Pushed out by a replacement (replace_equipped parks the old item in the first free slot).
        session->swap_equipped(1, EquipSlot::Chest, id);
        session->replace_equipped(EquipSlot::Chest, make(chest_b, 6, 10.0f, 5));
        verify("replaced by another item");

        // The other item, a different slot, the same trip.
        session->grant_item(9, glove);
        session->equip_item(9, EquipSlot::Hands, glove.id);
        session->unequip_item(EquipSlot::Hands, 9, glove.id);
        const auto items = all_items(session->snapshot());
        check(items.count(glove.id) && items.at(glove.id) == glove, label + " / hands item unchanged");

        // Another rarity tier of the same item is a different stack (CharacterInventory::same_stack: a quality of the same
        // tier is the same stack). The twin takes the next tier's floor, or the one below at the top tier.
        ItemInstance twin = original;
        const uint8_t tier = rarity_tier_of_quality(quality);
        twin.creation->quality = kRarityQualityFloors[tier + 1u < kRarityQualityFloors.size() ? tier + 1u : tier - 1u];
        check(!CharacterInventory::same_stack(original, twin), label + " / another rarity tier is a different stack");
    }

    if (failures) {
        std::cerr << "test_equip_quality_roundtrip: " << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "test_equip_quality_roundtrip: ok (" << qualities.size() << " qualities)\n";
    return 0;
}

int main() {
    try { return run(); }
    catch (const std::exception& e) { std::cerr << "test_equip_quality_roundtrip: threw: " << e.what() << "\n"; return 2; }
}
