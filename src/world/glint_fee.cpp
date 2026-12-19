// The bodies of world/glint_fee.h.
#include "world/glint_fee.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <utility>

namespace aoc::world {

namespace {

/// One item of each tier, in Dull Glint: `rates[i]` is tier i's worth in tier i-1 (rates[0] is unused; a tier with no rate is 10).
std::vector<uint64_t> tier_worth(size_t tiers, const std::vector<uint32_t>& rates) {
    std::vector<uint64_t> worth(tiers, 1);
    for (size_t tier = 1; tier < tiers; ++tier) worth[tier] = worth[tier - 1] * std::max<uint32_t>(1, tier < rates.size() ? rates[tier] : 10);
    return worth;
}

/// What the bags hold of each Glint tier: the stacks, in the order the craft reads the bags, how many items they add up to, and the tier's rate (what GlintPayment::plan reads).
struct TierRead {
    std::vector<std::vector<const items::ItemInstance*>> stacks;
    std::vector<uint64_t> held;
    std::vector<uint32_t> rates;
};

TierRead read_tiers(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers) {
    TierRead out;
    out.stacks.resize(tiers.size());
    out.held.assign(tiers.size(), 0);
    out.rates.reserve(tiers.size());
    for (size_t tier = 0; tier < tiers.size(); ++tier) {
        out.stacks[tier] = detail::held_stacks(inventory, tiers[tier].item_id);
        for (const auto* stack : out.stacks[tier]) out.held[tier] += stack->quantity;
        out.rates.push_back(tiers[tier].rate);
    }
    return out;
}

}  // namespace

std::optional<GlintPayment> GlintPayment::plan(const std::vector<uint64_t>& held, const std::vector<uint32_t>& rates, uint64_t cost) {
    GlintPayment out;
    out.take.assign(held.size(), 0);
    const auto worth = tier_worth(held.size(), rates);  // one item of each tier, in Dull Glint
    uint64_t left = cost;
    for (size_t tier = held.size(); tier-- > 0;) {  // rule 1
        if (worth[tier] > left) continue;
        out.take[tier] = std::min(held[tier], left / worth[tier]);
        left -= out.take[tier] * worth[tier];
    }
    if (!left) return out;
    // Rule 2. Every item still held is worth more than `left`: its tier was too big for what was owed, or took
    // all that fit and left less than one of them. The smallest such tier covers.
    for (size_t tier = 0; tier < held.size(); ++tier) {
        if (out.take[tier] >= held[tier]) continue;
        ++out.take[tier];
        out.cover_tier = tier;
        out.change = worth[tier] - left;  // the overshoot, which rule 3 gives back
        return out;
    }
    return std::nullopt;  // every item held is taken and `left` is still owed
}

std::optional<GlintFeePayment> plan_glint_payment(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers, uint64_t fee) {
    // What is held of each tier, and in which stacks, in the order the craft reads the bags.
    const auto read = read_tiers(inventory, tiers);
    const auto& stacks = read.stacks;
    const auto chosen = GlintPayment::plan(read.held, read.rates, fee);
    if (!chosen) return std::nullopt;

    GlintFeePayment out;
    // What each stack (by instance) still holds as the takes are listed: one stack can be taken from twice, Kal Torhum's T2 x10 for 8 and then for the covering item.
    std::map<std::string, uint32_t> left;
    // Lists `count` items of `tier`, stack by stack; what no stack could give is returned (the plan counted the stacks, so it is 0).
    const auto take_from = [&](size_t tier, uint64_t count) {
        for (const auto* stack : stacks[tier]) {
            if (!count) break;
            auto& rest = left.try_emplace(stack->id, stack->quantity).first->second;
            const auto n = static_cast<uint32_t>(std::min<uint64_t>(count, rest));
            if (!n) continue;
            out.takes.push_back({stack->id, tiers[tier].item_id, n, detail::quality_of(*stack), false});
            rest -= n;
            count -= n;
        }
        return count;
    };
    // Rule 1, the highest tier first. The covering item is rule 2's: it is counted in its tier by the plan, and listed last, alone.
    for (size_t tier = tiers.size(); tier-- > 0;) {
        const bool covers = chosen->cover_tier && *chosen->cover_tier == tier;
        if (take_from(tier, chosen->take[tier] - (covers ? 1 : 0))) return std::nullopt;
    }
    if (chosen->cover_tier) {
        if (take_from(*chosen->cover_tier, 1)) return std::nullopt;
        // Rule 3: the overshoot, in the tiers below the covering item.
        const std::vector<items::GlintTier> below(tiers.begin(), tiers.begin() + static_cast<std::ptrdiff_t>(*chosen->cover_tier));
        out.change = items::split_glint(chosen->change, below);
    }
    out.paid = fee + chosen->change;
    return out;
}

std::optional<GlintFeePayment> plan_glint_payment_exact(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers, uint64_t fee) {
    if (!fee) return std::nullopt;
    const auto read = read_tiers(inventory, tiers);
    // What rule 1 alone pays: the fee, less what is left once it has taken what it can (`worth - change` of the covering item rule 2 would add), and everything
    // held when the bags do not even hold the fee. Paying that amount takes the very same items (rule 1 on a smaller amount takes the same, tier by tier) and
    // nothing is left over for rule 2, so no change comes back.
    const auto chosen = GlintPayment::plan(read.held, read.rates, fee);
    uint64_t covered = fee;
    if (!chosen) covered = glint_held(inventory, tiers);
    else if (chosen->cover_tier) covered = fee - (tier_worth(read.held.size(), read.rates)[*chosen->cover_tier] - chosen->change);
    if (!covered) return std::nullopt;
    return plan_glint_payment(inventory, tiers, covered);
}

uint64_t glint_held(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers) {
    uint64_t total = 0, unit = 1;
    for (size_t i = 0; i < tiers.size(); ++i) {
        if (i) unit *= std::max<uint32_t>(1, tiers[i].rate);
        for (const auto* stack : detail::held_stacks(inventory, tiers[i].item_id)) total += stack->quantity * unit;
    }
    return total;
}

items::InventorySnapshot with_takes_put_back(const items::InventorySnapshot& before, items::InventorySnapshot taken, const std::vector<StationCraftTake>& takes) {
    std::map<std::string, uint32_t> put_back;   // by stack
    for (const auto& take : takes) put_back[take.instance_id] += take.quantity;
    using Cells = std::map<uint32_t, items::ItemInstance>;
    const auto restored = [&put_back](const Cells& was, Cells now) {
        for (const auto& [cell, stack] : was) {
            const auto back = put_back.find(stack.id);
            if (back == put_back.end()) continue;
            const auto left = now.find(cell);
            auto again = stack;
            again.quantity = (left != now.end() && left->second.id == stack.id ? left->second.quantity : 0) + back->second;
            now[cell] = std::move(again);
        }
        return now;
    };
    taken.backpack = restored(before.backpack, std::move(taken.backpack));
    taken.quest = restored(before.quest, std::move(taken.quest));
    for (const auto& [bag, cells] : before.resource_bags)
        if (auto now = restored(cells, taken.resource_bag(bag)); !now.empty()) taken.resource_bags[bag] = std::move(now);
    return taken;
}

}  // namespace aoc::world
