#pragma once
// One 994 turn-in, planned (game_server/commissions.inl handle_turn_in_items): which of the character's stacks
// go to which commission, so a commission's materials are taken once and only what it still needs. A request
// may name one commission in several deliveries (the QuestRecordId fallback resolves each to the same one); each
// delivery sees what the earlier ones already set aside for it, so the stacks taken never exceed its target --
// CommissionBook::credit stops at the target, and anything taken past it would be gone with nothing credited.
#include "world/commission_state.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

class CommissionDeliveryPlan {
public:
    struct Held { std::string id; uint64_t item_id = 0; uint32_t quantity = 0; };
    struct Take { std::string id; uint32_t quantity = 0; };
    struct Credit { CommissionInstance* commission = nullptr; uint32_t quantity = 0; };

    explicit CommissionDeliveryPlan(const std::vector<Held>& held) {
        for (const auto& stack : held) held_[lower(stack.id)] = stack;
    }

    /// Sets aside for `commission`, from the stacks `named` (stack id, quantity the client offered) that are `item`, up to what the
    /// commission still needs less what this plan already set aside for it, and never more of a stack
    /// than the character holds less what this plan already takes of it. How many were set aside.
    uint32_t allocate(CommissionInstance& commission, uint64_t item,
                      const std::vector<std::pair<std::string, uint32_t>>& named) {
        return allocate(commission, std::vector<uint64_t>{item}, named);
    }

    /// The same for a TurnIn whose filter takes any of `items` (sorted; Commission::turn_in_items_at): a stack of any
    /// of them counts, and they count together up to the one target (a mayoral War commission's 20 of 13 resources).
    uint32_t allocate(CommissionInstance& commission, const std::vector<uint64_t>& items,
                      const std::vector<std::pair<std::string, uint32_t>>& named) {
        uint32_t need = commission.remaining();   // the current objective's: a fishing commission's TurnIn after its Collect
        need -= std::min(need, set_aside(commission));
        uint32_t took = 0;
        for (const auto& [guid, quantity] : named) {
            if (!need) break;
            const auto stack = held_.find(lower(guid));
            if (stack == held_.end() || !std::binary_search(items.begin(), items.end(), stack->second.item_id)) continue;
            const auto& id = stack->second.id;
            uint32_t already = 0;
            for (const auto& t : takes_)
                if (t.id == id) already += t.quantity;
            const uint32_t n =
                std::min({quantity, need, stack->second.quantity - std::min(already, stack->second.quantity)});
            if (!n) continue;
            takes_.push_back({id, n});
            need -= n;
            took += n;
        }
        if (took) {
            auto it = std::find_if(credits_.begin(), credits_.end(),
                                   [&](const Credit& c) { return c.commission == &commission; });
            if (it == credits_.end()) credits_.push_back({&commission, took});
            else it->quantity += took;
        }
        return took;
    }

    /// What this plan sets aside for `commission` so far.
    uint32_t set_aside(const CommissionInstance& commission) const {
        for (const auto& c : credits_)
            if (c.commission == &commission) return c.quantity;
        return 0;
    }
    /// The stacks to take, in the order set aside (one stack may appear more than once).
    const std::vector<Take>& takes() const { return takes_; }
    /// Each commission credited, once, with all that was set aside for it, in first-delivery order.
    const std::vector<Credit>& credits() const { return credits_; }

private:
    static std::string lower(std::string text) {
        for (auto& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return text;
    }
    std::map<std::string, Held> held_;
    std::vector<Take> takes_;
    std::vector<Credit> credits_;
};

}  // namespace aoc::world
