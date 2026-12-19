#include "features/commissions/net/commission_progress.h"

#include "world/commission_steps.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace aoc::net {

void CommissionProgress::harvested(ClientState& cs, const std::string& client_key,
                                   const aoc::world::CharacterSnapshot& state, uint64_t interaction) {
    const auto& catalog = sink_.catalog();
    if (catalog.empty() || !interaction) return;
    auto* book = sink_.book(cs, state);
    if (!book) return;
    const double now = std::ceil(sink_.synchronized_seconds());
    // credit() moves a count in place and adds or erases no instance, so the pointers crediting_harvest returns hold.
    for (auto* c : book->crediting_harvest(catalog, interaction)) {
        const int step = c->step();
        const auto added = book->credit(*c, 1, now);
        if (!added) continue;
        sink_.changed(cs, client_key, state, *c, added, fmt::format("harvest at interaction {:#x}", interaction),
                      c->done() || c->step() != step);
    }
}

bool CommissionProgress::holding(ClientState& cs, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state) {
    const auto& catalog = sink_.catalog();
    if (catalog.empty()) return true;
    auto* book = sink_.book(cs, state);
    if (!book) return true;  // no commissions to count: nothing needed the bags
    auto collecting = book->collecting(catalog);
    if (collecting.empty()) return true;  // the bags are read only for a character with a Collect counting
    const auto held = sink_.held_items(state);
    if (!held) return false;
    const double now = std::ceil(sink_.synchronized_seconds());
    for (auto* c : collecting) {
        const auto* commission = catalog.commission(c->quest);
        if (!commission) continue;
        int64_t n = 0;
        for (const auto item : commission->filter_items) {
            const auto stacks = held->find(item);
            if (stacks != held->end()) n += std::max<int64_t>(0, stacks->second);
        }
        const int step = c->step();
        const uint32_t was = c->count;
        const auto capped = static_cast<uint32_t>(std::min<int64_t>(n, std::numeric_limits<uint32_t>::max()));
        if (!book->hold(*c, capped, now)) continue;
        sink_.changed(cs, client_key, state, *c, c->count > was ? c->count - was : 0, fmt::format("{} held", n),
                      c->done() || c->step() != step);
    }
    return true;
}

uint32_t CommissionProgress::reach(ClientState& cs, const std::string& client_key,
                                   const aoc::world::CharacterSnapshot& state, aoc::world::CommissionInstance& commission,
                                   const std::vector<uint32_t>& steps, const std::string& why) {
    const auto& catalog = sink_.catalog();
    const auto* row = catalog.commission(commission.quest);
    auto* book = sink_.book(cs, state);
    if (!row || !book) return 0;
    const auto before = commission.steps_done;
    const auto reached = book->reach_steps(catalog, commission, steps);
    if (!reached) return 0;
    std::string named;
    for (uint32_t k = 0; k < row->steps.size(); ++k)
        if (aoc::world::commission_step_reached(commission.steps_done, k) && !aoc::world::commission_step_reached(before, k))
            named += fmt::format("{}point {} of {} ({})", named.empty() ? "" : ", ", k + 1, row->steps.size(),
                                 row->steps[k].objective_name);
    // Field 2 goes with every reach: the points reached are aggregated and the points they woke have a StartTime (field 3 follows
    // field 2, the circles of the points now active that the client does not hold).
    sink_.changed(cs, client_key, state, commission, reached, fmt::format("reached {}; {}", named, why), true);
    return reached;
}

uint32_t CommissionProgress::interacted(ClientState& cs, const std::string& client_key,
                                        const aoc::world::CharacterSnapshot& state, uint64_t actor_def) {
    auto* book = sink_.book(cs, state);
    if (!book) return 0;
    uint32_t reached = 0;
    // reach() changes an instance in place and adds or erases none, so the pointers interacting() returns hold.
    for (const auto& use : book->interacting(sink_.catalog(), actor_def))
        reached += reach(cs, client_key, state, *use.instance, use.steps, fmt::format("used actor def {:#x}", actor_def));
    return reached;
}

uint32_t CommissionProgress::reach_lowest(ClientState& cs, const std::string& client_key,
                                          const aoc::world::CharacterSnapshot& state,
                                          aoc::world::CommissionInstance& commission, uint32_t n, const std::string& why) {
    const auto& catalog = sink_.catalog();
    auto* book = sink_.book(cs, state);
    if (!book) return 0;
    uint32_t reached = 0;
    while (reached < n) {
        const auto step = book->lowest_active_step(catalog, commission);
        if (!step) break;
        const auto marked = reach(cs, client_key, state, commission, {*step}, why);
        if (!marked) break;
        reached += marked;
    }
    return reached;
}

}  // namespace aoc::net
