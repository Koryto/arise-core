// ============================================================================
//  tests/test_crate_back_move_edges.cpp
//
//  Direct behavioral edge tests for CrateBackMove::run against a recording fake
//  ICrateBackPort (features/caravans/net/crate_back_move.h, crate_back_move.cpp).
//  Ground truth and contract:
//    1. Valid load and unload forwardings to ICrateBackPort::move_crate:
//       way, vehicle GUID, whole ItemInstance with all meaningful fields,
//       and candidate store next containing or missing the crate, while
//       the input store remains unmodified.
//    2. Success announcement order:
//       Load: move -> back -> container
//       Unload: move -> container -> back
//       Forwarding: client instigator and returned CrateBackChange reach
//       announce_back_change unmodified.
//    3. Both announcement failures:
//       Load: move -> back -> container -> contents
//       Unload: move -> container -> contents -> back
//       Exactly one container_contents fallback occurs.
//    4. Fallback contents store selection under container-send failure:
//       uses moved.store when present; otherwise candidate store next.
//       Checked in both directions with observably different stores.
//    5. Transaction done=true without change:
//       skips announce_back_change completely, still sends container_event,
//       and invokes container_contents if container_event fails.
//    6. Transaction done=false refusal:
//       yields Status::Failed with respective reason prefixes:
//       Load: "the crate could not come off the back: " + moved.why
//       Unload: "the back refused the crate: " + moved.why
//       Preserves healed, unresolved, why, store, and change in result.moved.
//       Makes zero announcement or fallback calls.
//    7. Simultaneous-invalid-input precedence:
//       wrong back slot before quantity > 1;
//       quantity > 1 before out-of-grid vehicle slot;
//       out-of-grid vehicle slot before missing back;
//       unload empty/wrong-instance vehicle slot before occupied back.
//       Every validation refusal makes zero transaction or announcement calls.
//
//  The suite builds with -DNDEBUG, so <cassert> compiles to nothing; CHECK aborts
//  in every build.
// ============================================================================
#include "features/caravans/data/commit_outcome.h"
#include "features/caravans/data/crate_store.h"
#include "features/caravans/net/crate_back_move.h"
#include "features/caravans/net/crate_move.h"
#include "features/caravans/net/crate_rules.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::items::CrateOrigin;
using aoc::items::EquipSlot;
using aoc::items::InventorySnapshot;
using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::net::CrateBackChange;
using aoc::net::CrateBackMove;
using aoc::net::CrateMoved;
using aoc::net::CrateStore;
using aoc::net::CrateWay;
using aoc::net::ICrateBackPort;
using aoc::net::crate_rules::Refusal;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::GuidHex;
using aoc::protocol::emit::ItemInstanceCodec;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::ItemStorageEventWire;
using aoc::protocol::emit::StorageEventContainerWire;
using aoc::protocol::emit::StorageSlotReference;
using Status = aoc::protocol::emit::ItemStorageEventCodec::Status;

constexpr uint64_t kMadeTicks = 639058533760000000ULL;
constexpr uint64_t kNodeOrigin = 0x62d024b45678ULL;

const std::string kInstigator = "92504ac5641d495f9446142c8c2a64c9";
const std::string kVehicleGuid = GuidHex::format(std::array<uint32_t, 4>{0x10000001u, 0x20000001u, 0x30000001u, 0x40000001u});
const FIntrepidNetworkGUID kContainer{0x3000010, 0, 0};
const FIntrepidNetworkGUID kEquipment{0x1000005, 0, 0};

ItemInstance crate_n(uint32_t n) {
    ItemInstance crate;
    crate.id = GuidHex::format(std::array<uint32_t, 4>{0x10000000u + 100 + n, 0x20000000u + 100 + n, 0x30000000u + 100 + n, 0x40000000u + 100 + n});
    crate.variant.item_id = 0x5429e85c4d73002dULL + n;
    crate.variant.variation_id = 0; // The plain item wire codec supports no variation.
    crate.creation = ItemCreationState{n, 100.0f, kMadeTicks + n};
    crate.quantity = 1;
    crate.crate = CrateOrigin{GuidHex::format(std::array<uint32_t, 4>{0x10000000u + 200 + n, 0x20000000u + 200 + n, 0x30000000u + 200 + n, 0x40000000u + 200 + n}), kNodeOrigin + n};
    return crate;
}

CrateBackMove::Voice test_voice() {
    return CrateBackMove::Voice{
        "[EdgeTest]", "tester", "the wagon", "loads", "into", "unloads", "from", "", "slots held"
    };
}

ItemStorageEventWire make_wire_event(
    bool from_vehicle,
    uint32_t equip_slot,
    uint32_t vehicle_slot,
    const std::string& instance_id,
    uint32_t quantity,
    const ItemInstance* item_payload,
    const std::string& instigator = kInstigator)
{
    ItemStorageEventWire event;
    event.event_type = static_cast<uint8_t>(ItemStorageEventCodec::EventType::Move);
    event.instigating_client = instigator;

    if (item_payload) {
        event.item = ItemInstanceCodec::from_owned(*item_payload);
    }

    if (!from_vehicle) {
        // Load: source is back (equipment), target is container (vehicle)
        event.source.storage = kEquipment;
        event.source.status = ItemStorageEventCodec::kStatusUnset;
        event.source.slots.push_back(StorageSlotReference{equip_slot, quantity, instance_id});

        StorageEventContainerWire target;
        target.storage = kContainer;
        target.status = ItemStorageEventCodec::kStatusUnset;
        target.slots.push_back(StorageSlotReference{vehicle_slot, 1, std::string()});
        event.targets.push_back(std::move(target));
    } else {
        // Unload: source is container (vehicle), target is back (equipment)
        event.source.storage = kContainer;
        event.source.status = ItemStorageEventCodec::kStatusUnset;
        event.source.slots.push_back(StorageSlotReference{vehicle_slot, quantity, instance_id});

        StorageEventContainerWire target;
        target.storage = kEquipment;
        target.status = ItemStorageEventCodec::kStatusUnset;
        target.slots.push_back(StorageSlotReference{equip_slot, 1, std::string()});
        event.targets.push_back(std::move(target));
    }

    return event;
}

void check_crate_exact(const ItemInstance& got, const ItemInstance& expected, const std::string& context) {
    CHECK((got == expected), context + ": the crate is the same item, field for field");
}

void check_refusal(const std::optional<Refusal>& got, Status expected_status, const std::string& expected_why, const std::string& context) {
    CHECK((got.has_value()), context + ": expected refusal to be present");
    CHECK((got->status == expected_status),
          context + ": status was " + std::to_string(static_cast<unsigned>(got->status)) +
          ", expected " + std::to_string(static_cast<unsigned>(expected_status)));
    CHECK((got->why == expected_why),
          context + ": reason was \"" + got->why + "\", expected \"" + expected_why + "\"");
}

class RecordingFakePort final : public ICrateBackPort {
public:
    std::optional<ItemInstance> back_crate;
    std::optional<CrateMoved> custom_move_result;
    bool back_change_success = true;
    bool container_event_success = true;

    int crate_on_back_calls = 0;
    std::vector<std::string> call_order;

    struct MoveCall {
        std::string vehicle_guid;
        CrateWay way = CrateWay::Load;
        CrateStore next;
        ItemInstance crate;
    };
    std::vector<MoveCall> move_calls;

    struct BackChangeCall {
        CrateBackChange change;
        std::string instigator;
    };
    std::vector<BackChangeCall> back_change_calls;

    size_t container_event_calls = 0;

    struct ContainerContentsCall {
        CrateStore store;
    };
    std::vector<ContainerContentsCall> container_contents_calls;

    ~RecordingFakePort() override = default;

    std::optional<ItemInstance> crate_on_back() override {
        ++crate_on_back_calls;
        return back_crate;
    }

    CrateMoved move_crate(const std::string& vehicle_guid, CrateWay way, const CrateStore& next, const ItemInstance& crate) override {
        call_order.push_back("move");
        move_calls.push_back(MoveCall{vehicle_guid, way, next, crate});
        if (custom_move_result.has_value()) {
            return *custom_move_result;
        }
        CrateMoved out;
        out.done = true;
        out.store = next;
        InventorySnapshot before, after;
        (way == CrateWay::Load ? before : after).equipment[EquipSlot::CargoHold] = crate;
        out.change = CrateBackChange{std::move(before), std::move(after)};
        return out;
    }

    bool announce_back_change(const CrateBackChange& change, const std::string& instigator) override {
        call_order.push_back("back");
        back_change_calls.push_back(BackChangeCall{change, instigator});
        return back_change_success;
    }

    bool container_event(const BunchWriter&) override {
        call_order.push_back("container");
        ++container_event_calls;
        return container_event_success;
    }

    void container_contents(const CrateStore& store) override {
        call_order.push_back("contents");
        container_contents_calls.push_back(ContainerContentsCall{store});
    }
};

// ----------------------------------------------------------------------------
// Case 1: Valid Load vs. Unload transaction calls & input store immutability
// ----------------------------------------------------------------------------
void test_case_1_valid_load_and_unload_move_crate() {
    // 1A. Valid Load:
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateStore input_store = CrateStore::of_size(3, 1);
        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);

        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, input_store, false, test_voice()};
        const auto result = CrateBackMove::run(port, req);

        CHECK((!result.refusal.has_value()), "Case 1 load: must succeed without refusal");
        CHECK((result.moved.done), "Case 1 load: transaction must be done");
        CHECK((port.move_calls.size() == 1), "Case 1 load: exactly one move_crate call");

        const auto& call = port.move_calls[0];
        CHECK((call.way == CrateWay::Load), "Case 1 load: CrateWay must be Load");
        CHECK((call.vehicle_guid == kVehicleGuid), "Case 1 load: vehicle GUID must be unchanged");
        check_crate_exact(call.crate, crate, "Case 1 load: crate argument to move_crate");

        // Candidate store next contains the crate in slot 0, slots 1 and 2 empty
        CHECK((call.next.capacity() == 3), "Case 1 load candidate: capacity 3");
        CHECK((call.next.held() == 1), "Case 1 load candidate: 1 held");
        CHECK((call.next.slots[0].has_value()), "Case 1 load candidate: slot 0 occupied");
        check_crate_exact(*call.next.slots[0], crate, "Case 1 load candidate: slot 0 contents");
        CHECK((!call.next.slots[1].has_value()), "Case 1 load candidate: slot 1 empty");
        CHECK((!call.next.slots[2].has_value()), "Case 1 load candidate: slot 2 empty");

        // Caller input store remains unchanged (0 held, 3 empty slots)
        CHECK((input_store.capacity() == 3), "Case 1 load: input store capacity unchanged");
        CHECK((input_store.held() == 0), "Case 1 load: input store held count remains 0");
        CHECK((!input_store.slots[0].has_value()), "Case 1 load: input store slot 0 still empty");
        CHECK((!input_store.slots[1].has_value()), "Case 1 load: input store slot 1 still empty");
        CHECK((!input_store.slots[2].has_value()), "Case 1 load: input store slot 2 still empty");
    }

    // 1B. Valid Unload:
    {
        RecordingFakePort port;
        port.back_crate = std::nullopt; // back is free

        const auto crate_existing = crate_n(1);
        const auto crate_unloading = crate_n(2);
        CrateStore input_store = CrateStore::of_size(3, 1);
        input_store.slots[0] = crate_existing;
        input_store.slots[1] = crate_unloading;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 1, crate_unloading.id, 1, &crate_unloading);

        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, input_store, true, test_voice()};
        const auto result = CrateBackMove::run(port, req);

        CHECK((!result.refusal.has_value()), "Case 1 unload: must succeed without refusal");
        CHECK((result.moved.done), "Case 1 unload: transaction must be done");
        CHECK((port.move_calls.size() == 1), "Case 1 unload: exactly one move_crate call");

        const auto& call = port.move_calls[0];
        CHECK((call.way == CrateWay::Unload), "Case 1 unload: CrateWay must be Unload");
        CHECK((call.vehicle_guid == kVehicleGuid), "Case 1 unload: vehicle GUID must be unchanged");
        check_crate_exact(call.crate, crate_unloading, "Case 1 unload: crate argument to move_crate");

        // Candidate store next contains crate_existing in slot 0, slot 1 emptied, slot 2 empty
        CHECK((call.next.capacity() == 3), "Case 1 unload candidate: capacity 3");
        CHECK((call.next.held() == 1), "Case 1 unload candidate: 1 held");
        CHECK((call.next.slots[0].has_value()), "Case 1 unload candidate: slot 0 occupied");
        check_crate_exact(*call.next.slots[0], crate_existing, "Case 1 unload candidate: slot 0 preserved");
        CHECK((!call.next.slots[1].has_value()), "Case 1 unload candidate: slot 1 emptied");
        CHECK((!call.next.slots[2].has_value()), "Case 1 unload candidate: slot 2 empty");

        // Caller input store remains unchanged (2 held, slot 1 still occupied)
        CHECK((input_store.capacity() == 3), "Case 1 unload: input store capacity unchanged");
        CHECK((input_store.held() == 2), "Case 1 unload: input store held count remains 2");
        CHECK((input_store.slots[0].has_value()), "Case 1 unload: input store slot 0 still occupied");
        CHECK((input_store.slots[1].has_value()), "Case 1 unload: input store slot 1 still occupied");
        check_crate_exact(*input_store.slots[1], crate_unloading, "Case 1 unload: input store slot 1 crate");
        CHECK((!input_store.slots[2].has_value()), "Case 1 unload: input store slot 2 still empty");
    }

    std::puts("  [ok] Case 1: valid load and unload pass expected parameters and preserve input store");
}

// ----------------------------------------------------------------------------
// Case 2: Announcement order and unaltered forwarding
// ----------------------------------------------------------------------------
void test_case_2_announcement_order_and_forwarding() {
    // 2A. Successful load: move -> back -> container
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateBackChange expected_change;
        expected_change.before.owner_id = "lance_load_instigator";
        expected_change.before.revision = 101;
        expected_change.before.equipment[EquipSlot::CargoHold] = crate;
        expected_change.after.owner_id = "lance_load_instigator";
        expected_change.after.revision = 102;

        CrateMoved custom_moved;
        custom_moved.done = true;
        custom_moved.store = CrateStore::of_size(3, 1);
        custom_moved.change = expected_change;
        port.custom_move_result = custom_moved;

        const std::string test_client = "abcdef0123456789abcdef0123456789";
        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate, test_client);

        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};
        const auto result = CrateBackMove::run(port, req);

        CHECK((!result.refusal.has_value()), "Case 2 load: success expected");
        const std::vector<std::string> expected_order{"move", "back", "container"};
        CHECK((port.call_order == expected_order), "Case 2 load: order must be move, back, container");

        CHECK((port.back_change_calls.size() == 1), "Case 2 load: exactly one announce_back_change call");
        CHECK((port.back_change_calls[0].instigator == test_client), "Case 2 load: instigator forwarded unchanged");
        CHECK((port.back_change_calls[0].change.before == expected_change.before), "Case 2 load: change.before forwarded unchanged");
        CHECK((port.back_change_calls[0].change.after == expected_change.after), "Case 2 load: change.after forwarded unchanged");
        CHECK((port.container_event_calls == 1), "Case 2 load: exactly one container_event call");
        CHECK((port.container_contents_calls.empty()), "Case 2 load: no contents fallback on success");
    }

    // 2B. Successful unload: move -> container -> back
    {
        RecordingFakePort port;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        CrateBackChange expected_change;
        expected_change.before.owner_id = "lance_unload_instigator";
        expected_change.before.revision = 201;
        expected_change.after.owner_id = "lance_unload_instigator";
        expected_change.after.revision = 202;
        expected_change.after.equipment[EquipSlot::CargoHold] = crate;

        CrateMoved custom_moved;
        custom_moved.done = true;
        custom_moved.store = CrateStore::of_size(3, 1);
        custom_moved.change = expected_change;
        port.custom_move_result = custom_moved;

        const std::string test_client = "fe0123456789abcdef0123456789abcd";
        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate, test_client);

        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};
        const auto result = CrateBackMove::run(port, req);

        CHECK((!result.refusal.has_value()), "Case 2 unload: success expected");
        const std::vector<std::string> expected_order{"move", "container", "back"};
        CHECK((port.call_order == expected_order), "Case 2 unload: order must be move, container, back");

        CHECK((port.back_change_calls.size() == 1), "Case 2 unload: exactly one announce_back_change call");
        CHECK((port.back_change_calls[0].instigator == test_client), "Case 2 unload: instigator forwarded unchanged");
        CHECK((port.back_change_calls[0].change.before == expected_change.before), "Case 2 unload: change.before forwarded unchanged");
        CHECK((port.back_change_calls[0].change.after == expected_change.after), "Case 2 unload: change.after forwarded unchanged");
        CHECK((port.container_event_calls == 1), "Case 2 unload: exactly one container_event call");
        CHECK((port.container_contents_calls.empty()), "Case 2 unload: no contents fallback on success");
    }

    std::puts("  [ok] Case 2: load records move, back, container; unload records move, container, back; change forwarded intact");
}

// ----------------------------------------------------------------------------
// Case 3: Both announcement methods returning false
// ----------------------------------------------------------------------------
void test_case_3_both_announcements_fail_order_and_fallback() {
    // 3A. Load failure order: move, back, container, contents
    {
        RecordingFakePort port;
        port.back_change_success = false;
        port.container_event_success = false;

        const auto crate = crate_n(1);
        port.back_crate = crate;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 3 load: helper run finishes without refusal");

        const std::vector<std::string> expected_order{"move", "back", "container", "contents"};
        CHECK((port.call_order == expected_order), "Case 3 load: order must be move, back, container, contents");
        CHECK((port.container_contents_calls.size() == 1), "Case 3 load: exactly one container_contents fallback");
    }

    // 3B. Unload failure order: move, container, contents, back
    {
        RecordingFakePort port;
        port.back_change_success = false;
        port.container_event_success = false;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 3 unload: helper run finishes without refusal");

        const std::vector<std::string> expected_order{"move", "container", "contents", "back"};
        CHECK((port.call_order == expected_order), "Case 3 unload: order must be move, container, contents, back");
        CHECK((port.container_contents_calls.size() == 1), "Case 3 unload: exactly one container_contents fallback");
    }

    std::puts("  [ok] Case 3: dual announcement failures give exact order and exactly one container_contents fallback");
}

// ----------------------------------------------------------------------------
// Case 4: Fallback contents store selection (moved.store vs candidate next)
// ----------------------------------------------------------------------------
void test_case_4_fallback_contents_store_selection() {
    // Build an observably different store from any 3-slot candidate:
    // width 5, height 1, holding two distinct crates at slot 0 and slot 4.
    CrateStore distinct_returned_store = CrateStore::of_size(5, 1);
    distinct_returned_store.slots[0] = crate_n(10);
    distinct_returned_store.slots[4] = crate_n(14);
    CHECK((distinct_returned_store.capacity() == 5), "Distinct store capacity");
    CHECK((distinct_returned_store.held() == 2), "Distinct store held count");

    // 4A. Load with returned moved.store present
    {
        RecordingFakePort port;
        port.container_event_success = false; // trigger fallback
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = distinct_returned_store;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        CrateBackMove::run(port, req);
        CHECK((port.container_contents_calls.size() == 1), "Case 4A: exactly one fallback call");
        const auto& sent_store = port.container_contents_calls[0].store;
        CHECK((sent_store == distinct_returned_store), "Case 4A load: fallback must send returned moved.store");
    }

    // 4B. Load with returned moved.store absent (std::nullopt) -> uses candidate next
    {
        RecordingFakePort port;
        port.container_event_success = false;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = std::nullopt; // sink knows no store
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        CrateBackMove::run(port, req);
        CHECK((port.container_contents_calls.size() == 1), "Case 4B: exactly one fallback call");
        const auto& sent_store = port.container_contents_calls[0].store;
        CHECK((sent_store.capacity() == 3), "Case 4B load: capacity matches candidate store");
        CHECK((sent_store.held() == 1), "Case 4B load: held matches candidate store");
        CHECK((sent_store.slots[0].has_value()), "Case 4B load: candidate slot 0 holds crate");
        check_crate_exact(*sent_store.slots[0], crate, "Case 4B load: candidate slot 0 crate");
        CHECK((sent_store != distinct_returned_store), "Case 4B load: candidate is observably different from returned store");
    }

    // 4C. Unload with returned moved.store present
    {
        RecordingFakePort port;
        port.container_event_success = false;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[1] = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = distinct_returned_store;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 1, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        CrateBackMove::run(port, req);
        CHECK((port.container_contents_calls.size() == 1), "Case 4C: exactly one fallback call");
        const auto& sent_store = port.container_contents_calls[0].store;
        CHECK((sent_store == distinct_returned_store), "Case 4C unload: fallback must send returned moved.store");
    }

    // 4D. Unload with returned moved.store absent (std::nullopt) -> uses candidate next
    {
        RecordingFakePort port;
        port.container_event_success = false;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[1] = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = std::nullopt;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 1, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        CrateBackMove::run(port, req);
        CHECK((port.container_contents_calls.size() == 1), "Case 4D: exactly one fallback call");
        const auto& sent_store = port.container_contents_calls[0].store;
        CHECK((sent_store.capacity() == 3), "Case 4D unload: capacity matches candidate store");
        CHECK((sent_store.held() == 0), "Case 4D unload: held count is 0 (slot 1 emptied)");
        CHECK((!sent_store.slots[1].has_value()), "Case 4D unload: slot 1 is empty in candidate");
        CHECK((sent_store != distinct_returned_store), "Case 4D unload: candidate is observably different from returned store");
    }

    std::puts("  [ok] Case 4: fallback contents sends returned moved.store when present, else candidate store");
}

// ----------------------------------------------------------------------------
// Case 5: done=true without change skips back announcement
// ----------------------------------------------------------------------------
void test_case_5_done_without_change_skips_back_but_announces_container() {
    // 5A. Load without change, container_event succeeds:
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = CrateStore::of_size(3, 1);
        moved.change = std::nullopt; // inventory unreadable after commit
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 5A load: success expected");
        CHECK((port.back_change_calls.empty()), "Case 5A load: announce_back_change must be skipped");
        CHECK((port.container_event_calls == 1), "Case 5A load: container_event must still be sent");
        CHECK((port.container_contents_calls.empty()), "Case 5A load: no contents fallback when container succeeds");
        const std::vector<std::string> expected_order{"move", "container"};
        CHECK((port.call_order == expected_order), "Case 5A load: order is move, container");
    }

    // 5B. Load without change, container_event fails -> triggers container_contents:
    {
        RecordingFakePort port;
        port.container_event_success = false;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = CrateStore::of_size(3, 1);
        moved.change = std::nullopt;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 5B load: success expected");
        CHECK((port.back_change_calls.empty()), "Case 5B load: announce_back_change must be skipped");
        CHECK((port.container_event_calls == 1), "Case 5B load: container_event attempted");
        CHECK((port.container_contents_calls.size() == 1), "Case 5B load: container_contents fallback invoked");
        const std::vector<std::string> expected_order{"move", "container", "contents"};
        CHECK((port.call_order == expected_order), "Case 5B load: order is move, container, contents");
    }

    // 5C. Unload without change, container_event succeeds:
    {
        RecordingFakePort port;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = CrateStore::of_size(3, 1);
        moved.change = std::nullopt;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 5C unload: success expected");
        CHECK((port.back_change_calls.empty()), "Case 5C unload: announce_back_change must be skipped");
        CHECK((port.container_event_calls == 1), "Case 5C unload: container_event must still be sent");
        CHECK((port.container_contents_calls.empty()), "Case 5C unload: no contents fallback when container succeeds");
        const std::vector<std::string> expected_order{"move", "container"};
        CHECK((port.call_order == expected_order), "Case 5C unload: order is move, container");
    }

    // 5D. Unload without change, container_event fails -> triggers container_contents:
    {
        RecordingFakePort port;
        port.container_event_success = false;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        CrateMoved moved;
        moved.done = true;
        moved.store = CrateStore::of_size(3, 1);
        moved.change = std::nullopt;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((!result.refusal.has_value()), "Case 5D unload: success expected");
        CHECK((port.back_change_calls.empty()), "Case 5D unload: announce_back_change must be skipped");
        CHECK((port.container_event_calls == 1), "Case 5D unload: container_event attempted");
        CHECK((port.container_contents_calls.size() == 1), "Case 5D unload: container_contents fallback invoked");
        const std::vector<std::string> expected_order{"move", "container", "contents"};
        CHECK((port.call_order == expected_order), "Case 5D unload: order is move, container, contents");
    }

    std::puts("  [ok] Case 5: done=true without change skips back announcement; container failure triggers fallback");
}

// ----------------------------------------------------------------------------
// Case 6: done=false refusal preserving metadata and exact reason prefixes
// ----------------------------------------------------------------------------
void test_case_6_done_false_refusal_preserves_metadata_and_reasons() {
    CrateStore custom_preserved_store = CrateStore::of_size(4, 1);
    custom_preserved_store.slots[2] = crate_n(8);

    CrateBackChange custom_preserved_change;
    custom_preserved_change.before.owner_id = "failed_tx_owner";
    custom_preserved_change.before.revision = 777;
    custom_preserved_change.before.equipment[EquipSlot::CargoHold] = crate_n(7);
    custom_preserved_change.after.owner_id = "failed_tx_owner_after";
    custom_preserved_change.after.revision = 778;
    custom_preserved_change.after.equipment[EquipSlot::CargoHold] = crate_n(8);

    // 6A. Load refusal prefix: "the crate could not come off the back: "
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        CrateMoved moved;
        moved.done = false;
        moved.healed = true;
        moved.unresolved = false;
        moved.why = "character persistence row lock conflict";
        moved.store = custom_preserved_store;
        moved.change = custom_preserved_change;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((result.refusal.has_value()), "Case 6 load: refusal expected");
        CHECK((result.refusal->status == Status::Failed), "Case 6 load: status must be Failed");

        const std::string expected_prefix = "the crate could not come off the back: ";
        const std::string expected_why = expected_prefix + "character persistence row lock conflict";
        CHECK((result.refusal->why == expected_why), "Case 6 load: reason must match code prefix + why");

        // Verify result.moved preservation
        CHECK((!result.moved.done), "Case 6 load: moved.done is false");
        CHECK((result.moved.healed), "Case 6 load: moved.healed preserved");
        CHECK((!result.moved.unresolved), "Case 6 load: moved.unresolved preserved as false");
        CHECK((result.moved.why == "character persistence row lock conflict"), "Case 6 load: moved.why preserved");
        CHECK((result.moved.store.has_value() && *result.moved.store == custom_preserved_store), "Case 6 load: moved.store preserved");
        CHECK((result.moved.change.has_value() && result.moved.change->before == custom_preserved_change.before), "Case 6 load: moved.change.before preserved");
        CHECK((result.moved.change.has_value() && result.moved.change->after == custom_preserved_change.after), "Case 6 load: moved.change.after preserved");

        // Verify zero announcements or fallback
        CHECK((port.back_change_calls.empty()), "Case 6 load: zero back announcement calls");
        CHECK((port.container_event_calls == 0), "Case 6 load: zero container event calls");
        CHECK((port.container_contents_calls.empty()), "Case 6 load: zero fallback contents calls");
        const std::vector<std::string> expected_order{"move"};
        CHECK((port.call_order == expected_order), "Case 6 load: order is only move");
    }

    // 6B. Unload refusal prefix: "the back refused the crate: "
    {
        RecordingFakePort port;
        port.back_crate = std::nullopt;

        const auto crate = crate_n(2);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        CrateMoved moved;
        moved.done = false;
        moved.healed = false;
        moved.unresolved = true;
        moved.why = "inventory rejected equipment update";
        moved.store = custom_preserved_store;
        moved.change = custom_preserved_change;
        port.custom_move_result = moved;

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        CHECK((result.refusal.has_value()), "Case 6 unload: refusal expected");
        CHECK((result.refusal->status == Status::Failed), "Case 6 unload: status must be Failed");

        const std::string expected_prefix = "the back refused the crate: ";
        const std::string expected_why = expected_prefix + "inventory rejected equipment update";
        CHECK((result.refusal->why == expected_why), "Case 6 unload: reason must match code prefix + why");

        // Verify result.moved preservation
        CHECK((!result.moved.done), "Case 6 unload: moved.done is false");
        CHECK((!result.moved.healed), "Case 6 unload: moved.healed preserved as false");
        CHECK((result.moved.unresolved), "Case 6 unload: moved.unresolved preserved");
        CHECK((result.moved.why == "inventory rejected equipment update"), "Case 6 unload: moved.why preserved");
        CHECK((result.moved.store.has_value() && *result.moved.store == custom_preserved_store), "Case 6 unload: moved.store preserved");
        CHECK((result.moved.change.has_value() && result.moved.change->before == custom_preserved_change.before), "Case 6 unload: moved.change.before preserved");
        CHECK((result.moved.change.has_value() && result.moved.change->after == custom_preserved_change.after), "Case 6 unload: moved.change.after preserved");

        // Verify zero announcements or fallback
        CHECK((port.back_change_calls.empty()), "Case 6 unload: zero back announcement calls");
        CHECK((port.container_event_calls == 0), "Case 6 unload: zero container event calls");
        CHECK((port.container_contents_calls.empty()), "Case 6 unload: zero fallback contents calls");
        const std::vector<std::string> expected_order{"move"};
        CHECK((port.call_order == expected_order), "Case 6 unload: order is only move");
    }

    std::puts("  [ok] Case 6: done=false gives Status::Failed with respective reason prefixes and preserves all moved metadata");
}

// ----------------------------------------------------------------------------
// Case 7: Simultaneous-invalid-input precedence
// ----------------------------------------------------------------------------
void test_case_7_simultaneous_invalid_input_precedence() {
    // 7.1 Wrong back slot before quantity > 1
    // Load: equip_slot 1 != 53, quantity 2 > 1
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        const ItemStorageEventWire event = make_wire_event(
            false, 1, 0, crate.id, 2, &crate); // equip slot 1, quantity 2
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidSlot, "slot 1 of the equipment is not the back (53)",
                      "Case 7.1 load: wrong back slot before quantity > 1");
        CHECK((port.move_calls.empty()), "Case 7.1 load: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.1 load: zero announcements");
    }
    // Unload: target equip_slot 1 != 53, quantity 2 > 1
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate;

        const ItemStorageEventWire event = make_wire_event(
            true, 1, 0, crate.id, 2, &crate); // equip slot 1, quantity 2
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidSlot, "slot 1 of the equipment is not the back (53)",
                      "Case 7.1 unload: wrong back slot before quantity > 1");
        CHECK((port.move_calls.empty()), "Case 7.1 unload: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.1 unload: zero announcements");
    }

    // 7.2 Quantity > 1 before out-of-grid vehicle slot
    // Load: back slot 53, quantity 2 > 1, vehicle slot 99 (out of grid, capacity 3)
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        port.back_crate = crate;

        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 99, crate.id, 2, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidQuantity, "a crate is one item",
                      "Case 7.2 load: quantity > 1 before out-of-grid slot");
        CHECK((port.move_calls.empty()), "Case 7.2 load: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.2 load: zero announcements");
    }
    // Unload: back slot 53, quantity 2 > 1, vehicle slot 99
    {
        RecordingFakePort port;
        const auto crate = crate_n(1);
        CrateStore store = CrateStore::of_size(3, 1);

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 99, crate.id, 2, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidQuantity, "a crate is one item",
                      "Case 7.2 unload: quantity > 1 before out-of-grid slot");
        CHECK((port.move_calls.empty()), "Case 7.2 unload: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.2 unload: zero announcements");
    }

    // 7.3 Out-of-grid vehicle slot before missing back
    // Load: vehicle slot 99 (out of grid), back carries no crate (missing back)
    {
        RecordingFakePort port;
        port.back_crate = std::nullopt; // missing back

        const auto crate = crate_n(1);
        const ItemStorageEventWire event = make_wire_event(
            false, static_cast<uint32_t>(EquipSlot::CargoHold), 99, crate.id, 1, &crate);
        const CrateStore store = CrateStore::of_size(3, 1);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, false, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidSlot, "slot 99 is outside the store's 3 slots",
                      "Case 7.3 load: out-of-grid before missing back");
        CHECK((port.crate_on_back_calls == 0), "Case 7.3 load: crate_on_back not even called");
        CHECK((port.move_calls.empty()), "Case 7.3 load: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.3 load: zero announcements");
    }

    // 7.4 Unload empty/wrong-instance vehicle slot before occupied back
    // 7.4A. Empty vehicle slot before occupied back:
    {
        RecordingFakePort port;
        port.back_crate = crate_n(9); // occupied back!

        CrateStore store = CrateStore::of_size(3, 1); // slot 0 empty
        const auto crate = crate_n(1);

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, crate.id, 1, &crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::NoItemInSlot, "slot 0 of the store is empty",
                      "Case 7.4A unload: empty vehicle slot before occupied back");
        CHECK((port.crate_on_back_calls == 0), "Case 7.4A unload: crate_on_back not even called");
        CHECK((port.move_calls.empty()), "Case 7.4A unload: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.4A unload: zero announcements");
    }
    // 7.4B. Wrong-instance vehicle slot before occupied back:
    {
        RecordingFakePort port;
        port.back_crate = crate_n(9); // occupied back!

        CrateStore store = CrateStore::of_size(3, 1);
        store.slots[0] = crate_n(1); // slot 0 holds crate 1

        const auto named_crate = crate_n(2); // request names crate 2

        const ItemStorageEventWire event = make_wire_event(
            true, static_cast<uint32_t>(EquipSlot::CargoHold), 0, named_crate.id, 1, &named_crate);
        const CrateBackMove::Request req{event, kContainer, kVehicleGuid, store, true, test_voice()};

        const auto result = CrateBackMove::run(port, req);
        check_refusal(result.refusal, Status::InvalidItem, "slot 0 holds another crate than the one the request names",
                      "Case 7.4B unload: wrong-instance vehicle slot before occupied back");
        CHECK((port.crate_on_back_calls == 0), "Case 7.4B unload: crate_on_back not even called");
        CHECK((port.move_calls.empty()), "Case 7.4B unload: zero transaction calls");
        CHECK((port.call_order.empty()), "Case 7.4B unload: zero announcements");
    }

    std::puts("  [ok] Case 7: simultaneous-invalid-input precedence matches helper order; zero transaction or announcement calls");
}

} // namespace

int main() {
    std::puts("test_crate_back_move_edges starting:");
    test_case_1_valid_load_and_unload_move_crate();
    test_case_2_announcement_order_and_forwarding();
    test_case_3_both_announcements_fail_order_and_fallback();
    test_case_4_fallback_contents_store_selection();
    test_case_5_done_without_change_skips_back_but_announces_container();
    test_case_6_done_false_refusal_preserves_metadata_and_reasons();
    test_case_7_simultaneous_invalid_input_precedence();
    std::puts("test_crate_back_move_edges: all checks passed");
    return 0;
}
