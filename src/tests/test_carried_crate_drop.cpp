// Ownership evidence and lifecycle retries for a carried crate's uncertain removal.
#include "features/inventory/net/carried_crate_drop.h"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// One armed allocation failure. Moving a snapshot's maps allocates on MSVC, so
// this reaches whatever the component allocates right after a ground insertion.
// libstdc++ moves allocate nothing: the scene that uses it fails before the fix
// only on MSVC (the Windows CI job); a GCC pass is not evidence for it.
namespace {
bool fail_next_allocation = false;
}
void* operator new(std::size_t size) {
    if (fail_next_allocation) {
        fail_next_allocation = false;
        throw std::bad_alloc{};
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc{};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* memory) noexcept { ::operator delete(memory); }
void operator delete[](void* memory, std::size_t) noexcept { ::operator delete(memory); }

namespace {
using namespace aoc::items;
using namespace aoc::net;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void check(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

ItemInstance original() {
    ItemInstance item{"11112222333344445555666677778888", {0x5429e8fa38110001ULL, 0},
                      ItemCreationState{3, 85.5f, 1759400000}, 1};
    item.crate = CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
    return item;
}
InventorySnapshot inventory() {
    InventorySnapshot result;
    result.owner_id = "carrier";
    result.class_name = "Fighter";
    result.backpack_capacity = 8;
    result.starting_equipment_granted = true;
    result.revision = 7;
    result.equipment.emplace(EquipSlot::CargoHold, original());
    result.equipment.emplace(EquipSlot::Chest, ItemInstance{"chest", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
    result.backpack.emplace(0, ItemInstance{"supplies", {0x1002, 0}, ItemCreationState{1, 0, 1000}, 3});
    return result;
}
CarriedCrateDropRequest request() {
    CarriedCrateDropRequest result;
    result.owner_id = "carrier";
    result.name = "Carrier";
    result.class_name = "Fighter";
    result.item = original();
    result.landing.spawn = {1000, 2000, 4000};
    result.landing.rest = {1000, 2000, 4030.2};
    result.landing.yaw_deg = 35;
    result.allocation.base = 0x1000100;
    result.guid_key = "death-crate:original";
    result.via = "death";
    result.died = true;
    return result;
}
InventorySnapshot removed(const InventorySnapshot& before) {
    auto result = before;
    result.equipment.erase(EquipSlot::CargoHold);
    ++result.revision;
    return result;
}

struct Sink final : ICarriedCrateDropSink {
    enum class Fault { Success, DefiniteRefusal, UnknownBeforeCommit, UnknownAfterCommit } fault = Fault::Success;
    InventorySnapshot durable = inventory();
    bool inventory_readable = true;
    bool registry_override = false;
    std::optional<bool> registration;
    // A durable removal writes the crate's row of item.ground_crates in its own transaction, and the row's insert registers the crate (#646, migration 190): after a commit the crate is
    // registered, by that row. `ground_row` models it; `other_registration` is another writer's registration of the crate (another owner's bags, another table), which is not the removal's.
    bool ground_row = false, other_registration = false;
    bool publish_allowed = true, publish_throws = false, notification_throws = false;
    bool fail_allocation_after_insertion = false;
    unsigned removals = 0, rereads = 0, releases = 0, notifications = 0;
    std::vector<CarriedCrateDropRequest> ground;
    std::optional<InventorySnapshot> notified_before, notified_after;

    CarriedCrateRemoval remove_carried(const CarriedCrateDropRequest& transfer) override {
        ++removals;
        check(durable.equipment.at(EquipSlot::CargoHold) == transfer.item, "removal addresses the original crate");
        if (fault == Fault::DefiniteRefusal) return {std::nullopt, false, "CHECK refused removal"};
        if (fault == Fault::UnknownBeforeCommit) return {std::nullopt, true, "transport failed before commit"};
        durable = removed(durable);
        if (fault == Fault::UnknownAfterCommit) return {std::nullopt, true, "commit reply lost"};
        return {durable, false, {}};
    }
    CarriedCrateRead reread_carried(const CarriedCrateDropRequest&) override {
        ++rereads;
        if (!inventory_readable) return {std::nullopt, std::nullopt};
        const bool carried = durable.equipment.contains(EquipSlot::CargoHold);
        const bool own_row = ground_row && !carried;  // the row is the removal's: a crate that left the back
        const std::optional<bool> registered = registry_override ? registration :
            std::optional<bool>{carried || own_row || other_registration};
        return {durable, registered, own_row && registered.value_or(false)};
    }
    bool publish_ground(const CarriedCrateDropRequest& transfer) override {
        if (publish_throws) throw std::runtime_error("allocation not published");
        if (!publish_allowed) return false;
        ground.push_back(transfer);
        if (fail_allocation_after_insertion) fail_next_allocation = true;
        return true;
    }
    void release_allocation(const CarriedCrateDropRequest&) override { ++releases; }
    void notify_published(const CarriedCrateDropRequest&, const InventorySnapshot& before,
                          const InventorySnapshot& after) override {
        ++notifications;
        notified_before = before;
        notified_after = after;
        if (notification_throws) throw std::runtime_error("peer went away during notification");
    }
    void exactly_one(const std::string& scene) const {
        const bool carried = durable.equipment.contains(EquipSlot::CargoHold);
        check(static_cast<size_t>(carried) + ground.size() == 1, scene + ": crate exists exactly once");
        if (carried) check(durable.equipment.at(EquipSlot::CargoHold) == original(), scene + ": original crate remains carried");
        if (!ground.empty()) {
            const auto expected = request();
            const auto& actual = ground.front();
            check(actual.item == expected.item, scene + ": instance, contents, creation, CrateGuid and node survive");
            check(actual.owner_id == expected.owner_id && actual.name == expected.name && actual.class_name == expected.class_name,
                  scene + ": original carrier identity survives");
            check(actual.landing.spawn == expected.landing.spawn && actual.landing.rest == expected.landing.rest &&
                  actual.landing.yaw_deg == expected.landing.yaw_deg, scene + ": original landing survives");
            check(actual.allocation.base == expected.allocation.base && actual.guid_key == expected.guid_key &&
                  actual.via == expected.via && actual.died == expected.died, scene + ": original allocation and death provenance survive");
        }
    }
};
} // namespace

int main() {
    unsigned failed = 0;
    const auto scene = [&](const char* name, const std::function<void()>& run) {
        try { run(); std::cout << "[ok] " << name << '\n'; }
        catch (const std::exception& error) { ++failed; std::cerr << "[FAIL] " << name << ": " << error.what() << '\n'; }
    };
    const auto now = Clock::time_point{} + 1000h;

    scene("successful removal publishes once", [&] {
        Sink sink;
        CarriedCrateDrop drops(sink);
        const auto before = sink.durable;
        const auto result = drops.begin(request(), before, now);
        check(result.state == CarriedCrateDropResult::State::Dropped, "successful transfer reports Dropped");
        check(!drops.pending("carrier") && sink.removals == 1 && sink.rereads == 0, "successful response settles without redundant reads");
        check(sink.notified_before == before && sink.notified_after == removed(before), "notification carries complete before and after inventories");
        drops.retry("carrier", now + 2s); drops.tick(now + 3s);
        sink.exactly_one("success");
        check(sink.ground.size() == 1 && sink.removals == 1 && sink.notifications == 1, "later lifecycle calls do not repeat transfer");
    });
    scene("definite refusal preserves original without reread", [&] {
        Sink sink; sink.fault = Sink::Fault::DefiniteRefusal;
        CarriedCrateDrop drops(sink);
        const auto before = sink.durable;
        const auto result = drops.begin(request(), before, now);
        check(result.state == CarriedCrateDropResult::State::StillCarried, "definite refusal reports StillCarried");
        check(sink.durable == before && !drops.pending("carrier") && sink.rereads == 0 && sink.releases == 1,
              "definite refusal retains inventory and releases unpublished allocation");
        sink.exactly_one("refusal");
    });
    scene("uncommitted unknown is proved still carried", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownBeforeCommit;
        CarriedCrateDrop drops(sink);
        const auto result = drops.begin(request(), sink.durable, now);
        check(result.state == CarriedCrateDropResult::State::StillCarried && !drops.pending("carrier"), "original inventory and registration prove no removal");
        check(sink.rereads == 1 && sink.releases == 1 && sink.ground.empty(), "proved no-commit publishes no duplicate");
        sink.exactly_one("uncommitted unknown");
    });
    scene("unchanged inventory proves no removal without registry", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownBeforeCommit;
        sink.registry_override = true; sink.registration = std::nullopt;
        CarriedCrateDrop drops(sink);
        const auto result = drops.begin(request(), sink.durable, now);
        check(result.state == CarriedCrateDropResult::State::StillCarried && !drops.pending("carrier"),
              "exact unchanged original inventory proves no commit even without a registry");
        check(sink.ground.empty() && sink.releases == 1, "no-commit proof releases allocation without a duplicate");
        sink.fault = Sink::Fault::Success;
        drops.begin(request(), sink.durable, now + 1s);
        sink.exactly_one("subsequent drop after transient no commit");
        check(sink.ground.size() == 1 && sink.removals == 2, "a later drop can proceed");
    });
    scene("committed unknown publishes only from exact proof", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit;
        CarriedCrateDrop drops(sink);
        const auto before = sink.durable;
        const auto result = drops.begin(request(), before, now);
        check(result.state == CarriedCrateDropResult::State::Dropped && sink.rereads == 1, "exact inventory-minus-original and no registration confirm commit");
        drops.retry("carrier", now); drops.tick(now + 2s);
        sink.exactly_one("committed unknown");
        check(sink.removals == 1 && sink.ground.size() == 1, "confirmed commit never repeats removal");
    });
    // The durable removal's own ground row registers the crate (migration 190). Before this rule the retry published only for a crate registered nowhere, so a drop whose commit answer was
    // lost was never proven: the crate never stood on the ground and the owner's saves stayed blocked.
    scene("a committed unknown registered by its own ground row is proven and published", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.ground_row = true;
        CarriedCrateDrop drops(sink);
        const auto result = drops.begin(request(), sink.durable, now);
        check(result.state == CarriedCrateDropResult::State::Dropped && sink.rereads == 1,
              "the crate is off the back, the inventory is exactly the removal's, and its registration is its own ground row: committed");
        check(!drops.pending("carrier") && !drops.writes_blocked("carrier"), "the owner's saves are not blocked");
        drops.retry("carrier", now + 1s); drops.tick(now + 2s);
        sink.exactly_one("ground row proof");
        check(sink.removals == 1 && sink.ground.size() == 1 && sink.notifications == 1, "published once, the removal never repeated");
    });
    scene("a ground row of the removal publishes a drop that was only retried later", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.ground_row = true; sink.inventory_readable = false;
        CarriedCrateDrop drops(sink);
        check(drops.begin(request(), sink.durable, now).state == CarriedCrateDropResult::State::Unresolved, "an unread outcome stays pending");
        check(drops.writes_blocked("carrier"), "and holds the owner's saves");
        sink.inventory_readable = true;
        drops.tick(now + 1s);
        sink.exactly_one("ground row proof after an unread outcome");
        check(!drops.pending("carrier") && !drops.writes_blocked("carrier") && sink.removals == 1, "the retry publishes it and releases the saves");
    });
    scene("a registration that is not the removal's own ground row keeps the drop unresolved", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.other_registration = true;
        CarriedCrateDrop drops(sink);
        check(drops.begin(request(), sink.durable, now).state == CarriedCrateDropResult::State::Unresolved,
              "the crate is registered, but not by a ground row of this removal: another writer's");
        drops.retry("carrier", now + 1s);
        check(sink.ground.empty() && drops.pending("carrier") && drops.writes_blocked("carrier") && sink.removals == 1,
              "nothing is published and nothing is written again");
        sink.other_registration = false;
        drops.retry("carrier", now + 2s);
        sink.exactly_one("the other registration left");
    });
    scene("a ground row proves nothing when the inventory is not exactly the removal's", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.ground_row = true; sink.inventory_readable = false;
        CarriedCrateDrop drops(sink);
        drops.begin(request(), sink.durable, now);
        sink.inventory_readable = true;
        ++sink.durable.revision;
        check(drops.retry("carrier", now + 1s).state == CarriedCrateDropResult::State::Unresolved && sink.ground.empty(),
              "another writer's revision on top of the removal: not this drop's proof, row or not");
        --sink.durable.revision;
        drops.retry("carrier", now + 2s);
        sink.exactly_one("the exact inventory back");
        check(sink.removals == 1, "proof retries never repeat removal");
    });
    scene("unread outcome retains immutable request across owner retry", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.inventory_readable = false;
        CarriedCrateDrop drops(sink);
        auto caller_request = request();
        auto before = sink.durable;
        check(drops.begin(caller_request, before, now).state == CarriedCrateDropResult::State::Unresolved, "unread outcome remains pending");
        caller_request.item.id = "new-instance"; caller_request.name = "new-name";
        caller_request.landing.spawn = {9, 9, 9}; caller_request.guid_key = "new-allocation";
        before.equipment.clear();
        drops.begin(caller_request, before, now); // repeated death/revive cannot replace the original pending intent
        check(sink.removals == 1 && sink.ground.empty() && drops.pending("carrier"), "repeated begin retries original without a second removal");
        drops.tick(now + 999ms);
        check(sink.ground.empty(), "tick waits for retry cadence");
        sink.inventory_readable = true;
        drops.tick(now + 1s);
        sink.exactly_one("recovered unread outcome");
        check(!drops.pending("carrier") && sink.removals == 1, "independent tick settles retained intent");
    });
    scene("unknown or present registry prevents ground publication", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.registry_override = true;
        sink.registration = std::nullopt;
        CarriedCrateDrop drops(sink);
        check(drops.begin(request(), sink.durable, now).state == CarriedCrateDropResult::State::Unresolved, "unknown registration is not absence proof");
        sink.registration = true;
        check(drops.retry("carrier", now + 1s).state == CarriedCrateDropResult::State::Unresolved, "registered instance, including another owner, cannot be duplicated");
        check(sink.ground.empty() && drops.pending("carrier") && sink.removals == 1, "ownership remains pending without additional writes");
        sink.registration = false;
        drops.retry("carrier", now + 2s);
        sink.exactly_one("registry proof recovered");
    });
    scene("revision and full inventory mismatches defer", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownAfterCommit; sink.inventory_readable = false;
        CarriedCrateDrop drops(sink);
        const auto before = sink.durable;
        drops.begin(request(), before, now);
        sink.inventory_readable = true;
        const auto expected = sink.durable;
        const auto must_defer = [&](const std::string& reason) {
            check(drops.retry("carrier", now + 1s).state == CarriedCrateDropResult::State::Unresolved, reason);
            check(sink.ground.empty() && drops.pending("carrier"), reason + ": no unproved publication");
        };
        ++sink.durable.revision; must_defer("unexpected revision");
        sink.durable = expected; --sink.durable.revision; must_defer("unchanged revision with missing crate");
        sink.durable = expected; ++sink.durable.backpack.at(0).quantity; must_defer("unrelated backpack content changed");
        sink.durable = expected; sink.durable.equipment.at(EquipSlot::Chest).creation->durability = 0; must_defer("unrelated equipment creation changed");
        sink.durable = expected; sink.durable.owner_id = "another-owner"; must_defer("inventory owner changed");
        sink.durable = expected; sink.durable.class_name = "Mage"; must_defer("inventory class changed");
        sink.durable = expected;
        drops.retry("carrier", now + 2s);
        sink.exactly_one("exact inventory recovered");
        check(sink.removals == 1, "proof retries never repeat removal");
    });
    scene("changed carried identity cannot be treated as original no commit", [&] {
        Sink sink; sink.fault = Sink::Fault::UnknownBeforeCommit; sink.inventory_readable = false;
        CarriedCrateDrop drops(sink);
        const auto before = sink.durable;
        drops.begin(request(), before, now);
        sink.inventory_readable = true;
        sink.durable.equipment.at(EquipSlot::CargoHold).id = "another-crate";
        check(drops.retry("carrier", now + 1s).state == CarriedCrateDropResult::State::Unresolved, "different carried instance does not release original intent");
        check(drops.pending("carrier") && sink.ground.empty() && sink.releases == 0, "conflicting evidence neither loses nor duplicates original");
        sink.durable = before;
        check(drops.retry("carrier", now + 2s).state == CarriedCrateDropResult::State::StillCarried, "original coherent evidence resolves as carried");
        sink.exactly_one("original restored");
    });
    scene("publication refusal and exception retain allocation for retry", [&] {
        for (bool throwing : {false, true}) {
            Sink sink; sink.publish_allowed = false; sink.publish_throws = throwing;
            CarriedCrateDrop drops(sink);
            check(drops.begin(request(), sink.durable, now).state == CarriedCrateDropResult::State::Unresolved, "unpublished committed transfer remains pending");
            check(drops.pending("carrier") && sink.ground.empty() && sink.releases == 0, "retained allocation can complete later");
            sink.publish_allowed = true; sink.publish_throws = false;
            drops.tick(now + 1s); drops.tick(now + 2s);
            sink.exactly_one("publication recovered");
            check(sink.removals == 1 && sink.ground.size() == 1 && !drops.pending("carrier"), "publication retry neither removes nor publishes twice");
        }
    });
    scene("notification failure after insertion cannot repeat publication", [&] {
        Sink sink; sink.notification_throws = true;
        CarriedCrateDrop drops(sink);
        check(drops.begin(request(), sink.durable, now).state == CarriedCrateDropResult::State::Dropped, "notification failure preserves confirmed ground publication");
        drops.retry("carrier", now + 1s); drops.tick(now + 2s);
        sink.exactly_one("notification failure");
        check(!drops.pending("carrier") && sink.ground.size() == 1 && sink.notifications == 1 && sink.removals == 1,
              "post-publication exception cannot repeat transfer");
    });
    scene("allocation failure after insertion cannot leave the transfer pending", [&] {
        Sink sink; sink.fail_allocation_after_insertion = true;
        CarriedCrateDrop drops(sink);
        auto state = CarriedCrateDropResult::State::NotPending;
        bool threw = false;
        try { state = drops.begin(request(), sink.durable, now).state; } catch (const std::bad_alloc&) { threw = true; }
        fail_next_allocation = false;
        sink.fail_allocation_after_insertion = false;
        check(!threw && state == CarriedCrateDropResult::State::Dropped,
              "insertion through the cleared pending entry does not throw");
        check(!drops.pending("carrier") && !drops.writes_blocked("carrier"), "a published crate unblocks the carrier");
        drops.retry("carrier", now + 1s); drops.tick(now + 2s);
        sink.exactly_one("allocation failure after insertion");
        check(sink.ground.size() == 1 && sink.removals == 1, "a later tick neither removes nor publishes again");
    });
    if (failed) std::cerr << "test_carried_crate_drop: " << failed << " scene(s) failed\n";
    return failed ? 1 : 0;
}