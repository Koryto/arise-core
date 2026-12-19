// A test bot's inventory lives in memory (it has no character row to save against);
// every other character still goes to the real repository.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/transient_inventory_repository.h"

#include <cassert>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace aoc::items;

namespace {
struct Base final : IInventoryRepository {
    std::map<std::string, InventorySnapshot> rows;
    int loads = 0, saves = 0;
    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        const_cast<Base*>(this)->loads++;
        const auto at = rows.find(owner);
        return at == rows.end() ? std::nullopt : std::optional{at->second};
    }
    void save(const InventorySnapshot& snapshot) override { saves++; rows[snapshot.owner_id] = snapshot; }
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override {
        if (rows.at(snapshot.owner_id).revision != loaded_revision) throw std::logic_error("stale revision");
        auto stored = snapshot;
        stored.revision = loaded_revision + 1;
        save(stored);
        return stored.revision;
    }
};

InventorySnapshot snapshot_of(const std::string& owner, uint32_t capacity) {
    InventorySnapshot s;
    s.owner_id = owner;
    s.class_name = "Bard";
    s.backpack_capacity = capacity;
    return s;
}
}  // namespace

int main() {
    Base base;
    TransientInventoryRepository repo(base);
    repo.hold("bot");

    // A held owner starts empty, saves stay in memory and are read back.
    assert(!repo.load("bot"));
    repo.save(snapshot_of("bot", 30));
    assert(base.saves == 0 && base.loads == 0 && base.rows.empty());
    const auto loaded = repo.load("bot");
    // golden-exempt: the capacity the test stored two lines up
    assert(loaded && loaded->backpack_capacity == 30 && loaded->class_name == "Bard");

    // A held snapshot that holds items loads back restorable: Inventory::restore throws on items
    // without the starting-grant marker, which made a bot's second !equip fail.
    auto with_item = snapshot_of("bot", 30);
    with_item.backpack.emplace(0, ItemInstance{"00000000000000000000000000000001", ItemVariant{0x5429e5e1ea100004ULL}, std::nullopt});
    assert(!with_item.starting_equipment_granted);
    repo.save(with_item);
    const auto kept = repo.load("bot");
    assert(kept && kept->backpack.size() == 1 && kept->starting_equipment_granted);
    StartingEquipmentCatalog catalog({{"Bard", {{EquipSlot::Chest, ItemVariant{1}}}}});
    catalog.allow_item(ItemVariant{0x5429e5e1ea100004ULL});
    CharacterInventory restored(kept->owner_id, kept->class_name, kept->backpack_capacity);
    restored.restore(catalog, *kept);
    assert(restored.snapshot().backpack.size() == 1);
    repo.save(snapshot_of("bot", 30));  // empty again: the marker is not invented
    assert(!repo.load("bot")->starting_equipment_granted);

    // Anyone else is the real repository's, both ways.
    repo.save(snapshot_of("player", 12));
    assert(base.saves == 1 && base.rows.count("player"));
    const auto real = repo.load("player");
    // golden-exempt: the capacity the test stored two lines up
    assert(real && real->backpack_capacity == 12 && base.loads == 1);
    assert(!repo.holds("player") && repo.holds("bot"));

    // Releasing drops the bot's items: a later login under the same id starts clean.
    repo.release("bot");
    assert(!repo.holds("bot") && !repo.load("bot"));
    repo.hold("bot");
    assert(!repo.load("bot"));

    // Forward the session's loaded revision, rather than bypassing the durable
    // repository's concurrency check via its unconditional save().
    auto player = *repo.load("player");
    assert(repo.save_from(player, player.revision) == player.revision + 1);
    bool stale = false;
    try { repo.save_from(player, player.revision); } catch (const std::logic_error&) { stale = true; }
    assert(stale);

    bool blocked = false;
    repo.set_write_blocked([&](const std::string& owner) { return blocked && owner == "bot"; });
    repo.save(with_item);
    const auto original = *repo.load("bot");
    auto [same, owned] = repo.reread_instance("bot", with_item.backpack.at(0).id);
    assert(same == original && owned);
    blocked = true;
    bool refused = false;
    try { repo.save(snapshot_of("bot", 99)); } catch (const std::logic_error&) { refused = true; }
    assert(refused && *repo.load("bot") == original);
    refused = false;
    try { repo.save_from(snapshot_of("bot", 99), original.revision); } catch (const std::logic_error&) { refused = true; }
    assert(refused && *repo.load("bot") == original);
    refused = false;
    try { repo.hold("bot"); } catch (const std::logic_error&) { refused = true; }
    assert(refused && *repo.load("bot") == original);
    // Reads and unrelated owners remain usable. Disconnect release is recorded
    // without destroying proof and is collected once recovery drops the guard.
    repo.save(snapshot_of("other", 12));
    assert(repo.load("other"));
    repo.release("bot");
    repo.finish_releases();
    assert(repo.holds("bot") && *repo.load("bot") == original);
    blocked = false;
    repo.finish_releases();
    assert(!repo.holds("bot"));
    repo.hold("bot");
    repo.save_from(original, original.revision);
    assert(*repo.load("bot") == original);
    // The coherent held-owner scan detects the instance in another owner too.
    auto moved = original;
    moved.owner_id = "other-bot";
    repo.hold(moved.owner_id);
    repo.save(moved);
    repo.save(snapshot_of("bot", 30));
    auto [removed, still_registered] = repo.reread_instance("bot", with_item.backpack.at(0).id);
    assert(removed && removed->backpack.empty() && still_registered);
    repo.release("other-bot");
    assert(!repo.reread_instance("bot", with_item.backpack.at(0).id).second);

    std::cout << "transient inventory ok" << std::endl;
}
