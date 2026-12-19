// The record of what the sides of a player trade are to become (items/staging_inventory_repository.h): loads come from
// the base repository, a save writes nothing and is only recorded -- with the revision it was derived from when it came
// from an InventorySession (save_from) -- and an owner is saved once, because a second save would have been derived
// from the base's inventory and not from the first save.
//
// In memory, no database: the base is a stand-in that counts every call. The storing of the records is
// test_player_trade_swap_db's.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/staging_inventory_repository.h"

#include <cassert>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace aoc::items;

namespace {

// The real repository's place: rows in memory, every call counted. save_from is the interface's own (it saves).
struct Base final : IInventoryRepository {
    std::map<std::string, InventorySnapshot> rows;
    mutable int loads = 0;
    int saves = 0, save_froms = 0;
    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        ++loads;
        const auto at = rows.find(owner);
        return at == rows.end() ? std::nullopt : std::optional<InventorySnapshot>(at->second);
    }
    void save(const InventorySnapshot& snapshot) override {
        ++saves;
        rows[snapshot.owner_id] = snapshot;
    }
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override {
        ++save_froms;
        return IInventoryRepository::save_from(snapshot, loaded_revision);
    }
};

// What a call threw, told apart exactly: invalid_argument is a logic_error too, and the two mean different things here.
enum class Thrown { Nothing, LogicError, InvalidArgument, Other };

template <class F>
Thrown thrown_by(F&& action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return Thrown::InvalidArgument;
    } catch (const std::logic_error&) {
        return Thrown::LogicError;
    } catch (...) {
        return Thrown::Other;
    }
    return Thrown::Nothing;
}

// An instance id is 32 lowercase hex digits, not zero (CharacterInventory::restore refuses anything else).
std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance ware(uint64_t n) { return ItemInstance{id_of(n), {0x3001, 0}, ItemCreationState{1, 100.0f, 777}, 1}; }

InventorySnapshot inventory_of(const std::string& owner, uint64_t revision, std::map<uint32_t, ItemInstance> items) {
    InventorySnapshot snapshot;
    snapshot.owner_id = owner;
    snapshot.class_name = "Fighter";
    snapshot.backpack_capacity = 10;
    snapshot.starting_equipment_granted = !items.empty();
    snapshot.revision = revision;
    snapshot.backpack = std::move(items);
    return snapshot;
}

}  // namespace

int main() {
    // The base holds anna at revision 3 with two items and bert at revision 7 with one; nobody else.
    Base base;
    base.rows["anna"] = inventory_of("anna", 3, {{0, ware(1)}, {1, ware(2)}});
    base.rows["bert"] = inventory_of("bert", 7, {{4, ware(3)}});
    const auto anna_stored = base.rows["anna"];
    const auto bert_stored = base.rows["bert"];
    StagingInventoryRepository staging(base);

    // Nothing is staged yet.
    assert(staging.staged().empty() && staging.find("anna") == nullptr);

    // A load is the base's, every time: the owner as stored, and nothing for an owner the base does not hold.
    {
        const auto loaded = staging.load("anna");
        assert(loaded && *loaded == anna_stored && base.loads == 1);
        assert(!staging.load("nobody") && base.loads == 2);
        assert(staging.staged().empty() && base.saves == 0 && base.save_froms == 0);
    }

    // save(): the snapshot is recorded as it came, with no loaded revision (a plain save names none); the base is
    // untouched and still the one that answers a load.
    const auto anna_next = inventory_of("anna", 4, {{0, ware(1)}, {1, ware(2)}, {2, ware(9)}});
    staging.save(anna_next);
    {
        assert(base.saves == 0 && base.save_froms == 0 && base.rows["anna"] == anna_stored && base.rows.size() == 2);
        assert(staging.staged().size() == 1);
        const StagedInventory* staged = staging.find("anna");
        assert(staged != nullptr && staged->snapshot == anna_next && !staged->loaded_revision.has_value());
        assert(staging.find("bert") == nullptr);
        // "A save made here is not read back": the load is still the base's old inventory.
        const auto loaded = staging.load("anna");
        assert(loaded && *loaded == anna_stored && !(*loaded == anna_next));
    }

    // save_from(): recorded with the revision it was derived from, and answers with the snapshot's own revision (what
    // the stored inventory carries after a save nobody raced), which is the one the session adopts.
    const auto bert_next = inventory_of("bert", 8, {});
    {
        const uint64_t adopted = staging.save_from(bert_next, 7);
        assert(adopted == 8);
        assert(base.saves == 0 && base.save_froms == 0 && base.rows["bert"] == bert_stored);
        const StagedInventory* staged = staging.find("bert");
        assert(staged != nullptr && staged->snapshot == bert_next);
        assert(staged->loaded_revision.has_value() && *staged->loaded_revision == 7);
        // The earlier owner's record is as it was.
        assert(staging.find("anna") != nullptr && staging.find("anna")->snapshot == anna_next &&
               !staging.find("anna")->loaded_revision.has_value());
    }

    // staged() is every owner once, in the order they were first saved.
    assert(staging.staged().size() == 2);
    assert(staging.staged()[0].snapshot.owner_id == "anna" && staging.staged()[1].snapshot.owner_id == "bert");

    // An owner is saved once: a second save, by either door, throws a logic_error and records nothing -- the first
    // record stays exactly as it was, and the base stays untouched.
    {
        const auto again = inventory_of("anna", 5, {{0, ware(1)}});
        assert(thrown_by([&] { staging.save(again); }) == Thrown::LogicError);
        assert(thrown_by([&] { staging.save_from(again, 4); }) == Thrown::LogicError);
        assert(thrown_by([&] { staging.save_from(bert_next, 7); }) == Thrown::LogicError);
        assert(staging.staged().size() == 2);
        assert(staging.find("anna")->snapshot == anna_next && !staging.find("anna")->loaded_revision.has_value());
        assert(staging.find("bert")->snapshot == bert_next && *staging.find("bert")->loaded_revision == 7);
        assert(base.saves == 0 && base.save_froms == 0 && base.rows["anna"] == anna_stored &&
               base.rows["bert"] == bert_stored);
    }

    // An inventory needs an owner: invalid_argument (not the duplicate's logic_error), nothing recorded.
    {
        InventorySnapshot nameless = inventory_of("", 1, {});
        assert(thrown_by([&] { staging.save(nameless); }) == Thrown::InvalidArgument);
        assert(thrown_by([&] { staging.save_from(nameless, 0); }) == Thrown::InvalidArgument);
        assert(staging.staged().size() == 2 && staging.find("") == nullptr);
        assert(base.saves == 0 && base.save_froms == 0);
    }

    // Through the real session: the steps of a trade are InventorySession calls on the staging repository. The session
    // loads the base's inventory, a step is recorded as {the snapshot at revision + 1, derived from the loaded revision}
    // and the session adopts the revision save_from answered; the base never sees it. A second step of the same owner
    // is refused whole -- a failed save publishes nothing, so the session still holds the first step.
    {
        Base fresh;
        fresh.rows["cora"] = inventory_of("cora", 5, {{0, ware(0x10)}});
        StagingInventoryRepository record(fresh);
        StartingEquipmentCatalog catalog({{"Fighter", {{EquipSlot::Chest, ItemVariant{1}}}}});
        catalog.allow_item(ItemVariant{0x3001, 0});

        InventorySession session(catalog, record, "cora", "Fighter", 10);
        assert(session.snapshot() == fresh.rows["cora"] && session.snapshot().revision == 5);
        session.grant_item(1, ware(0x11));
        assert(session.snapshot().revision == 6 && session.snapshot().backpack.size() == 2);
        assert(record.staged().size() == 1);
        const StagedInventory* staged = record.find("cora");
        assert(staged != nullptr && staged->snapshot == session.snapshot());
        assert(staged->loaded_revision.has_value() && *staged->loaded_revision == 5);
        assert(fresh.saves == 0 && fresh.save_froms == 0 && fresh.rows["cora"].revision == 5 &&
               fresh.rows["cora"].backpack.size() == 1);

        // The load is still the base's, so a second session starts from revision 5 again: its step would overwrite
        // the first, which is why it is refused.
        InventorySession second(catalog, record, "cora", "Fighter", 10);
        assert(second.snapshot().revision == 5 && second.snapshot().backpack.size() == 1);
        assert(thrown_by([&] { second.grant_item(2, ware(0x12)); }) == Thrown::LogicError);
        assert(second.snapshot().revision == 5 && second.snapshot().backpack.size() == 1);
        assert(thrown_by([&] { session.grant_item(2, ware(0x12)); }) == Thrown::LogicError);
        assert(session.snapshot().revision == 6 && session.snapshot().backpack.size() == 2);
        assert(record.staged().size() == 1 && record.find("cora")->snapshot.backpack.size() == 2);
        assert(fresh.saves == 0 && fresh.save_froms == 0);
    }

    std::cout << "staging inventory repository ok" << std::endl;
}
