// One 994 turn-in planned (world/commission_delivery.h): a commission's materials are taken once and only up to
// what it still needs -- also when the request names it in several deliveries (the QuestRecordId fallback), when a
// stack is named twice, and when one stack serves two commissions.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/commission_delivery.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using aoc::world::CommissionDeliveryPlan;
using aoc::world::CommissionInstance;

namespace {

constexpr uint32_t kOre = 0x2a, kHerb = 0x2b;
const std::string kA = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", kB = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
                  kH = "cccccccccccccccccccccccccccccccc";

CommissionInstance commission(uint32_t count, uint32_t target) {
    CommissionInstance c;
    c.count = count;
    c.target = target;
    return c;
}

uint32_t taken(const CommissionDeliveryPlan& plan, const std::string& id) {
    uint32_t n = 0;
    for (const auto& t : plan.takes())
        if (t.id == id) n += t.quantity;
    return n;
}

uint32_t total(const CommissionDeliveryPlan& plan) {
    uint32_t n = 0;
    for (const auto& t : plan.takes()) n += t.quantity;
    return n;
}

}  // namespace

int main() {
    const std::vector<CommissionDeliveryPlan::Held> held = {{kA, kOre, 10}, {kB, kOre, 10}, {kH, kHerb, 5}};

    // Two deliveries of one commission (needs 5 more): the second sees what the first set aside -- 5 taken, not 10.
    {
        CommissionDeliveryPlan plan(held);
        auto c = commission(0, 5);
        assert(plan.allocate(c, kOre, {{kA, 10}}) == 5);
        assert(plan.allocate(c, kOre, {{kB, 10}}) == 0);
        assert(total(plan) == 5 && taken(plan, kA) == 5 && taken(plan, kB) == 0);
        assert(plan.credits().size() == 1 && plan.credits()[0].commission == &c && plan.credits()[0].quantity == 5);
        assert(c.count == 0);  // the plan credits nothing itself
    }
    // A partly delivered commission (3 of 8): only its remaining 5 across the deliveries, split over stacks.
    {
        CommissionDeliveryPlan plan(held);
        auto c = commission(3, 8);
        assert(plan.allocate(c, kOre, {{kA, 2}}) == 2);
        assert(plan.allocate(c, kOre, {{kB, 10}}) == 3);
        assert(plan.allocate(c, kOre, {{kA, 10}}) == 0);
        assert(total(plan) == 5 && taken(plan, kA) == 2 && taken(plan, kB) == 3);
        assert(plan.credits().size() == 1 && plan.credits()[0].quantity == 5);
    }
    // One stack named twice in one delivery: never more of it than is held.
    {
        CommissionDeliveryPlan plan(held);
        auto c = commission(0, 50);
        assert(plan.allocate(c, kOre, {{kA, 8}, {kA, 8}}) == 10);
        assert(taken(plan, kA) == 10);
    }
    // One stack, two commissions: the second gets what is left of it, and each is credited its own share.
    {
        CommissionDeliveryPlan plan(held);
        auto first = commission(0, 7), second = commission(0, 7);
        assert(plan.allocate(first, kOre, {{kA, 10}}) == 7);
        assert(plan.allocate(second, kOre, {{kA, 10}}) == 3);
        assert(taken(plan, kA) == 10);
        assert(plan.credits().size() == 2 && plan.credits()[0].quantity == 7 && plan.credits()[1].quantity == 3);
    }
    // A done commission, the wrong item, a stack not held: nothing taken.
    {
        CommissionDeliveryPlan plan(held);
        auto done = commission(5, 5), c = commission(0, 5);
        assert(plan.allocate(done, kOre, {{kA, 10}}) == 0);
        assert(plan.allocate(c, kOre, {{kH, 5}}) == 0);
        assert(plan.allocate(c, kOre, {{"dddddddddddddddddddddddddddddddd", 5}}) == 0);
        assert(plan.takes().empty() && plan.credits().empty());
    }
    // Stack ids compare in any case; the take names the stack as held.
    {
        CommissionDeliveryPlan plan(held);
        auto c = commission(0, 2);
        assert(plan.allocate(c, kOre, {{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 5}}) == 2);
        assert(plan.takes().size() == 1 && plan.takes()[0].id == kA);
    }
    // Item ids are 64-bit record ids (a commission's `item`, ItemVariant::item_id): two whose low 32 bits match are
    // still two items, and a stack of one is not taken for a commission that wants the other.
    {
        const uint64_t ore = 0x5429e53baab20008ull, other = 0x6000000aaab20008ull;
        CommissionDeliveryPlan::Held stack;
        stack.id = kA;
        stack.item_id = ore;
        stack.quantity = 10;
        CommissionDeliveryPlan plan({stack});
        auto c = commission(0, 5);
        assert(plan.allocate(c, other, {{kA, 10}}) == 0);
        assert(plan.allocate(c, ore, {{kA, 10}}) == 5);
    }
    // A two-objective commission (a fishing one: a Collect, then a TurnIn): what it still needs is the current objective's.
    // While the Collect counts it needs the Collect's remainder; once that is done, the TurnIn's -- 10 here, not the
    // Collect's 20 less 20.
    {
        auto fish = commission(20, 20);
        fish.next.emplace();
        fish.next->target = 10;
        fish.next->count = 3;
        assert(fish.step() == 1 && fish.remaining() == 7);
        CommissionDeliveryPlan plan(held);
        assert(plan.allocate(fish, kOre, {{kA, 10}}) == 7);
        assert(plan.allocate(fish, kOre, {{kB, 10}}) == 0);
        assert(total(plan) == 7 && plan.credits().size() == 1 && plan.credits()[0].quantity == 7);
        // The Collect not yet done: the TurnIn sleeps and the remainder is the Collect's.
        auto early = commission(5, 20);
        early.next.emplace();
        early.next->target = 10;
        assert(early.step() == 0 && early.remaining() == 15);
    }
    // A TurnIn whose filter takes several items (a mayoral War commission's 20 of 13 T1 resources, C3): stacks of any of them
    // count together up to the one target, and a stack of an item the filter does not name is not taken.
    {
        CommissionDeliveryPlan plan(held);
        auto war = commission(0, 12);
        const std::vector<uint64_t> both{kOre, kHerb};  // sorted, as Commission::turn_in_items_at gives them
        assert(plan.allocate(war, both, {{kH, 5}, {kA, 10}}) == 12);
        assert(taken(plan, kH) == 5 && taken(plan, kA) == 7 && plan.credits().size() == 1 && plan.credits()[0].quantity == 12);
        CommissionDeliveryPlan herbs_only(held);
        auto herbs = commission(0, 12);
        assert(herbs_only.allocate(herbs, std::vector<uint64_t>{kHerb}, {{kA, 10}, {kH, 5}}) == 5 && taken(herbs_only, kA) == 0);
    }
    std::puts("test_commission_delivery: ok");
    return 0;
}
