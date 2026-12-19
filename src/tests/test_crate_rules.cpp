// What a crate store allows (features/caravans/net/crate_rules.h; docs/caravans.md M7.3 "What is refused" and M7.4 slice 5 part 2): the questions the wagon's F window (CaravanCargo) and Pack
// Crates (CratePacking) both ask of a store and of the back before a crate moves, as values in and a refusal or nothing out -- the status the client is answered under (EItemStorageErrors,
// the SDK's numbers: client type layout) and the reason the log gives. Held here, each by itself:
//
//   (a) a slot outside the grid is InvalidSlot, and the two questions that index the store never read past it;
//   (b) a slot a crate may go into is free: one that is taken while another is free is InvalidSlot, and a store with no free slot is SlotLimitReached whichever slot was named;
//   (c) a slot a crate may come out of holds one (NoItemInSlot) and it is the instance the request names (InvalidItem);
//   (d) the crate the client says is on its back is there (NoItemInSlot), is the one it names (InvalidItem) and can be told on the wire (InvalidItem) -- in that order;
//   (e) a back that is to take a crate carries none (InvalidSlot), and a crate that is not on the back can be told on the wire (InvalidItem);
//   (f) the rules are ONE implementation: CaravanCargo and CratePacking ask these functions and carry no copy of their words, so that the wagon's window and Pack Crates refuse the same drag the
//       same way (the sources are read, as the call-site pins of test_caravan_cargo are).
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing; CHECK aborts in every build.
#include "features/caravans/net/crate_rules.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::items::ItemCreationState;
using aoc::items::ItemInstance;
using aoc::net::CrateStore;
using aoc::net::crate_rules::Refusal;
using Status = aoc::protocol::emit::ItemStorageEventCodec::Status;

ItemInstance crate_n(uint32_t n) {
    ItemInstance crate;
    crate.id = std::string(31, '0') + static_cast<char>('a' + n);
    crate.variant.item_id = 0x5429e85c4d73002dULL;
    crate.creation = ItemCreationState{n, 100.0f, 639058533760000000ULL + n};
    crate.quantity = 1;
    return crate;
}

CrateStore store_of(std::initializer_list<uint32_t> taken, uint16_t slots = 3) {
    CrateStore store = CrateStore::of_size(slots, 1);
    for (const auto slot : taken) store.slots.at(slot) = crate_n(slot);
    return store;
}

// A refusal is exactly this status and exactly this reason.
void is_refusal(const std::optional<Refusal>& got, Status status, const std::string& why, const std::string& what) {
    CHECK(got.has_value(), what + ": refused");
    CHECK(got->status == status, what + ": under status " + std::to_string(static_cast<int>(status)) + ", not " + std::to_string(static_cast<int>(got->status)));
    CHECK(got->why == why, what + ": the reason is \"" + why + "\", not \"" + got->why + "\"");
}

void test_the_grid() {
    const auto store = store_of({});
    for (uint32_t slot = 0; slot < 3; ++slot) CHECK(!aoc::net::crate_rules::slot_exists(store, slot), "slot " + std::to_string(slot) + " of a store of three is one of its slots");
    is_refusal(aoc::net::crate_rules::slot_exists(store, 3), Status::InvalidSlot, "slot 3 is outside the store's 3 slots", "the slot after the last");
    is_refusal(aoc::net::crate_rules::slot_exists(store, 0xffffffffu), Status::InvalidSlot, "slot 4294967295 is outside the store's 3 slots", "the largest slot");
    is_refusal(aoc::net::crate_rules::slot_exists(CrateStore{}, 0), Status::InvalidSlot, "slot 0 is outside the store's 0 slots", "a store with no grid has no slot");
    // The two questions that index the store do not read past it: an outside slot is refused as the grid refuses it, taken or not, full or not.
    is_refusal(aoc::net::crate_rules::slot_is_free(store, 3), Status::InvalidSlot, "slot 3 is outside the store's 3 slots", "a crate into the slot after the last");
    is_refusal(aoc::net::crate_rules::slot_holds(store, 3, crate_n(0).id), Status::InvalidSlot, "slot 3 is outside the store's 3 slots", "a crate out of the slot after the last");
    is_refusal(aoc::net::crate_rules::slot_is_free(CrateStore{}, 0), Status::InvalidSlot, "slot 0 is outside the store's 0 slots", "a crate into a store with no grid");
    std::puts("  [ok] a slot outside the grid is InvalidSlot, and no question reads past it");
}

void test_room_for_a_crate() {
    CHECK(!aoc::net::crate_rules::slot_is_free(store_of({}), 1), "a free slot of an empty store");
    CHECK(!aoc::net::crate_rules::slot_is_free(store_of({0, 2}), 1), "a free slot of a store with others taken");
    is_refusal(aoc::net::crate_rules::slot_is_free(store_of({1}), 1), Status::InvalidSlot, "slot 1 holds a crate already", "a taken slot while two are free");
    is_refusal(aoc::net::crate_rules::slot_is_free(store_of({0, 1}), 1), Status::InvalidSlot, "slot 1 holds a crate already", "a taken slot while one is free");
    // A full store: whichever slot was named, there is no room, and that is a different answer (SlotLimitReached) from a slot that is taken.
    for (uint32_t slot = 0; slot < 3; ++slot)
        is_refusal(aoc::net::crate_rules::slot_is_free(store_of({0, 1, 2}), slot), Status::SlotLimitReached, "the store is full", "a full store, slot " + std::to_string(slot));
    is_refusal(aoc::net::crate_rules::slot_is_free(store_of({4}, 6), 4), Status::InvalidSlot, "slot 4 holds a crate already", "a taken slot of a store of six");
    std::puts("  [ok] a crate goes into a free slot: a taken one is InvalidSlot, a full store SlotLimitReached");
}

void test_a_crate_that_comes_out() {
    const auto store = store_of({1});
    CHECK(!aoc::net::crate_rules::slot_holds(store, 1, crate_n(1).id), "the crate the slot holds");
    is_refusal(aoc::net::crate_rules::slot_holds(store, 0, crate_n(1).id), Status::NoItemInSlot, "slot 0 of the store is empty", "an empty slot");
    is_refusal(aoc::net::crate_rules::slot_holds(store, 1, crate_n(2).id), Status::InvalidItem, "slot 1 holds another crate than the one the request names", "another crate's instance");
    is_refusal(aoc::net::crate_rules::slot_holds(store, 1, std::string()), Status::InvalidItem, "slot 1 holds another crate than the one the request names", "a request that names no instance");
    // Empty is asked before the instance: an empty slot is NoItemInSlot whatever instance the request names.
    is_refusal(aoc::net::crate_rules::slot_holds(store, 2, crate_n(1).id), Status::NoItemInSlot, "slot 2 of the store is empty", "an empty slot and an instance that is held elsewhere");
    std::puts("  [ok] a crate comes out of a slot that holds it: an empty one is NoItemInSlot, another crate InvalidItem");
}

void test_the_crate_on_the_back() {
    const auto crate = crate_n(1);
    CHECK(!aoc::net::crate_rules::back_holds(crate, crate.id), "the crate on the back, named");
    is_refusal(aoc::net::crate_rules::back_holds(std::nullopt, crate.id), Status::NoItemInSlot, "no crate is on the back", "a back with nothing on it");
    is_refusal(aoc::net::crate_rules::back_holds(crate, crate_n(2).id), Status::InvalidItem, "the crate on the back is not the one the request names", "another crate's instance");
    auto bare = crate;
    bare.creation.reset();
    is_refusal(aoc::net::crate_rules::back_holds(bare, bare.id), Status::InvalidItem, "the crate on the back has no creation state to put on the wire", "a crate with no creation state");
    // The order: the crate is there, then it is the one named, then it can be told: one that is the wrong crate and bare is the wrong crate first.
    is_refusal(aoc::net::crate_rules::back_holds(bare, crate_n(2).id), Status::InvalidItem, "the crate on the back is not the one the request names", "the wrong crate that cannot be told");
    is_refusal(aoc::net::crate_rules::back_holds(std::nullopt, std::string()), Status::NoItemInSlot, "no crate is on the back", "nothing on the back, nothing named");
    std::puts("  [ok] the crate on the back is there, is the one named and can be told, asked in that order");
}

void test_the_back_and_a_crate_that_is_not_on_it() {
    CHECK(!aoc::net::crate_rules::back_is_free(false), "a back that carries nothing takes a crate");
    is_refusal(aoc::net::crate_rules::back_is_free(true), Status::InvalidSlot, "the back carries a crate already", "a back that carries one");
    CHECK(!aoc::net::crate_rules::crate_can_be_told(crate_n(1)), "a crate with its creation state can be told");
    auto bare = crate_n(1);
    bare.creation.reset();
    is_refusal(aoc::net::crate_rules::crate_can_be_told(bare), Status::InvalidItem, "the crate has no creation state to put on the wire", "a crate with none");
    std::puts("  [ok] a back takes a crate when it carries none; a crate off the back is told when it has its creation state");
}

// ---- (f) one implementation ----------------------------------------------------------------------------------------------------

std::string read_source(const char* relative) {
    std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / relative, std::ios::binary);
    CHECK(input, std::string("source missing: ") + relative);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

bool has(std::string_view text, std::string_view needle) { return text.find(needle) != std::string_view::npos; }

void test_one_implementation() {
    const auto cargo = read_source("src/features/caravans/net/caravan_cargo.cpp");
    const auto packing = read_source("src/features/caravans/net/crate_packing.cpp");
    const auto back_move = read_source("src/features/caravans/net/crate_back_move.cpp");
    // The back's move -- ONE routine, which the wagon's window and the box of a stabled caravan both run -- asks every one of the five questions it has of the store and the back ...
    for (const char* call : {"crate_rules::slot_exists(request.store, slot)", "crate_rules::back_holds(on_back, instance)", "crate_rules::slot_is_free(request.store, slot)",
                             "crate_rules::slot_holds(request.store, slot, instance)", "crate_rules::back_is_free(port.crate_on_back().has_value())"})
        CHECK(has(back_move, call), std::string("CrateBackMove asks ") + call);
    CHECK(has(cargo, "CrateBackMove::run(port,") && has(packing, "CrateBackMove::run(port,") && !has(cargo, "crate_rules::"), "the wagon's window and the box run it, and the window asks no rule of its own");
    // ... and Pack Crates asks the vehicle's store the others, for the warehouse's crate tab.
    for (const char* call : {"crate_rules::slot_exists(vehicle.crates, vehicle_slot)", "crate_rules::slot_holds(vehicle.crates, vehicle_slot, instance)",
                             "crate_rules::slot_is_free(vehicle.crates, vehicle_slot)", "crate_rules::crate_can_be_told(crate)"})
        CHECK(has(packing, call), std::string("CratePacking asks ") + call);
    // Neither carries a copy of the words. (Pack Crates' own words for the crate TAB -- "holds another crate than the one the request names (a stale warehouse)", "holds nothing" -- are
    // its own question of another container, and are not the store's.)
    for (const char* words : {"holds a crate already", "the store is full", "of the store is empty", "no crate is on the back", "the crate on the back is not the one the request names",
                              "the back carries a crate already", "has no creation state to put on the wire", "is outside the store's"}) {
        CHECK(!has(cargo, words), std::string("CaravanCargo has no copy of \"") + words + "\"");
        CHECK(!has(back_move, words), std::string("CrateBackMove has no copy of \"") + words + "\"");
        CHECK(!has(packing, words), std::string("CratePacking has no copy of \"") + words + "\"");
    }
    CHECK(!has(cargo, "holds another crate than the one the request names"), "CaravanCargo has no copy of the store's words for another crate in a slot");
    CHECK(!has(packing, "of the vehicle's store holds another crate than the one the request names"), "nor has CratePacking, for the vehicle's store");
    std::puts("  [ok] CaravanCargo and CratePacking ask the rules and carry no copy of them");
}

}  // namespace

int main() {
    test_the_grid();
    test_room_for_a_crate();
    test_a_crate_that_comes_out();
    test_the_crate_on_the_back();
    test_the_back_and_a_crate_that_is_not_on_it();
    test_one_implementation();
    std::puts("test_crate_rules: all checks passed");
    return 0;
}
