// gathering_overflow (src/world/gathering/gathering_overflow.h): what a
// harvest's leftover items -- the part its bags could not take -- become
// on the ground, and where that ground pile opens (task t_a12ceaa2:
// leftovers must land on a pile, never vanish).
#include "world/gathering/gathering_overflow.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <set>
#include <string>

using namespace aoc::world;
using Position = std::array<double, 3>;

int main() {
    const Position instance{100, 200, 300}, live{10, 20, 30}, saved{1, 2, 3};
    constexpr double kFeet = 88.0;

    // The caller's own resolved spot wins, unchanged, whatever is known of
    // the harvester -- and needs no harvester position at all (the old gate
    // dropped the whole remainder when `position_current` was unknown).
    for (const auto& current : {std::optional<Position>{live}, std::optional<Position>{}}) {
        for (const auto& last : {std::optional<Position>{saved}, std::optional<Position>{}}) {
            const auto spot = gathering_overflow_spot(instance, current, last, kFeet);
            assert(spot && !spot->at_harvester && spot->at == instance);
        }
    }
    // No caller spot: the harvester's live position, dropped to the feet.
    {
        const auto spot = gathering_overflow_spot(std::nullopt, live, saved, kFeet);
        assert(spot && spot->at_harvester);
        assert(spot->at[0] == 10 && spot->at[1] == 20 && spot->at[2] == 30 - kFeet);
    }
    // No live position either: the last saved one, not nothing.
    {
        const auto spot = gathering_overflow_spot(std::nullopt, std::nullopt, saved, kFeet);
        assert(spot && spot->at_harvester);
        assert(spot->at[0] == 1 && spot->at[1] == 2 && spot->at[2] == 3 - kFeet);
    }
    // Nothing known anywhere: no spot (the caller logs the loss at error).
    assert(!gathering_overflow_spot(std::nullopt, std::nullopt, std::nullopt, kFeet));

    // The pile's slots: one per leftover, roll order, each its own fresh
    // instance id; the variant is the plain item, quantity and quality kept.
    int ids = 0;
    const auto next_id = [&ids] { return "instance-" + std::to_string(++ids); };
    const auto roomy = [](uint64_t) { return 1000u; };
    {
        const std::vector<RolledItem> unfit{
            {0x10, 5, 120, 0},   // a full bag's remainder
            {0x20, 1, 40, 0},    // an item no worn bag accepts at all
            {0x30, 0, 1, 0},     // nothing left of it: not a slot
            {0x10, 2, 120, 0},   // same item and quality again: same slot
            {0x10, 3, 90, 0},    // same item, other quality: its own slot
        };
        const auto items = gathering_overflow_pile_items(unfit, roomy, next_id);
        assert(items.size() == 3);
        assert(items.at(0).variant.item_id == 0x10 && items.at(0).variant.variation_id == 0);
        assert(items.at(0).quantity == 7 && items.at(0).quality == 120);
        assert(items.at(1).variant.item_id == 0x20 && items.at(1).quantity == 1 && items.at(1).quality == 40);
        assert(items.at(2).variant.item_id == 0x10 && items.at(2).quantity == 3 && items.at(2).quality == 90);
        assert(items.at(0).instance_id == "instance-1");
        assert(items.at(1).instance_id == "instance-2");
        assert(items.at(2).instance_id == "instance-3");
        // Every rolled unit that did not fit is on the pile: none lost.
        uint32_t rolled = 0, piled = 0;
        for (const auto& item : unfit) rolled += item.quantity;
        for (const auto& [slot, item] : items) piled += item.quantity;
        assert(rolled == piled);

        // The pile those slots make is the harvester's own
        // (LootPile::take refuses anyone else).
        LootPile pile("harvester", items);
        assert(pile.owner_character_id() == "harvester");
    }
    // Nothing left over: no slots (and so no pile).
    assert(gathering_overflow_pile_items({}, roomy, next_id).empty());
    assert(gathering_overflow_pile_items({{0x10, 0, 1, 0}}, roomy, next_id).empty());

    // No slot over the item's stack limit: a take grants the slot's whole
    // quantity as one stack, and grant_item refuses more than the limit, so
    // an oversized slot could never be taken back. Two leftovers of one
    // item (60 + 60, limit 100) become 100 + 20, not one slot of 120; a
    // non-resource rolled over its own limit (3, limit 1) becomes three
    // slots of 1; a limit of 0 counts as 1.
    {
        const auto limits = [](uint64_t item_id) -> uint32_t {
            return item_id == 0x10 ? 100u : item_id == 0x20 ? 1u : 0u;
        };
        const std::vector<RolledItem> unfit{
            {0x10, 60, 120, 0}, {0x20, 3, 40, 0}, {0x10, 60, 120, 0}, {0x30, 2, 1, 0}};
        const auto items = gathering_overflow_pile_items(unfit, limits, next_id);
        assert(items.size() == 7);
        assert(items.at(0).variant.item_id == 0x10 && items.at(0).quantity == 100);
        assert(items.at(1).variant.item_id == 0x10 && items.at(1).quantity == 20);
        for (uint32_t slot = 2; slot < 5; ++slot)
            assert(items.at(slot).variant.item_id == 0x20 && items.at(slot).quantity == 1 &&
                   items.at(slot).quality == 40);
        assert(items.at(5).variant.item_id == 0x30 && items.at(5).quantity == 1);
        assert(items.at(6).variant.item_id == 0x30 && items.at(6).quantity == 1);
        std::set<std::string> instances;
        for (const auto& [slot, item] : items) instances.insert(item.instance_id);
        assert(instances.size() == items.size());
        uint32_t rolled = 0, piled = 0;
        for (const auto& item : unfit) rolled += item.quantity;
        for (const auto& [slot, item] : items) piled += item.quantity;
        assert(rolled == piled);
    }

    // The pile's expiry (LootPile::expires_at / expired, the math
    // register_loot_pile and tick_loot_piles share): up for exactly its
    // lifetime, gone at the due moment itself, whatever the lifetime is set
    // to (AOC_LOOT_PILE_SECONDS, default kDefaultExpirySeconds).
    {
        using Clock = std::chrono::steady_clock;
        const Clock::time_point spawned{std::chrono::hours(1)};
        static_assert(LootPile::kDefaultExpirySeconds == 300);
        for (const uint32_t lifetime : {LootPile::kDefaultExpirySeconds, 10u, 86400u}) {
            const auto due = LootPile::expires_at(spawned, lifetime);
            assert(due - spawned == std::chrono::seconds(lifetime));
            assert(!LootPile::expired(due, spawned));
            assert(!LootPile::expired(due, due - std::chrono::milliseconds(1)));
            assert(LootPile::expired(due, due));
            assert(LootPile::expired(due, due + std::chrono::seconds(1)));
        }
        // A pile read back after a restart counts down what its row still
        // had, fractions included; one already past its time is due at once.
        const auto restored = LootPile::expires_at(spawned, 12.5);
        assert(restored - spawned == std::chrono::milliseconds(12500));
        assert(LootPile::expired(LootPile::expires_at(spawned, 0), spawned));
        assert(LootPile::expired(LootPile::expires_at(spawned, -30), spawned));
    }

    // Full bags, end to end over the pure halves: a harvest whose bags take
    // nothing of it still leaves every unit on one pile the harvester alone
    // can take back (no item loss), and that nobody else can.
    {
        const std::vector<RolledItem> unfit{{0x10, 4, 120, 0}, {0x20, 2, 40, 0}};
        const auto items = gathering_overflow_pile_items(unfit, roomy, next_id);
        const auto spot = gathering_overflow_spot(std::nullopt, live, saved, kFeet);
        assert(spot);  // a place to put it
        LootPile pile("harvester", items);
        const auto first = pile.items().begin();
        const uint32_t slot = first->first;
        const std::string instance = first->second.instance_id;
        bool refused = false;
        try {
            pile.take(slot, instance, "someone-else", first->second.quantity);
        } catch (const std::exception&) {
            refused = true;
        }
        assert(refused && pile.items().size() == 2);
        uint32_t taken = 0;
        while (!pile.empty()) {
            const auto& [s, item] = *pile.items().begin();
            const std::string id = item.instance_id;
            taken += pile.take(s, id, "harvester", item.quantity).quantity;
        }
        assert(taken == 6);
    }

    std::puts("test_gathering_overflow: all passed");
    return 0;
}
