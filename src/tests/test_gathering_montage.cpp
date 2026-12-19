// The client's gathering-montage loop plan (world/gathering/gathering_montage.h, a port of protocol-ref) and the axe
// harvest's pay delay built on it.
//
// Live probe 2026-10-13 (axe_probe.py, ~/.local/share/aoc-re-exports/2026-10-13-harvest-bar): an adolescent tree,
// FoliageData Duration 7.3615, the client's CM_M_ABLT_ChoppingLoop_Montage_OneHit SequenceLength 1.6667, TotalLoops 5,
// loops restarted at +1.80, +3.59, +5.38, +7.16 s (1.6333 / 0.9166 = 1.782 s apart) and the completion arrived at
// +7.44 s with the last loop still running: the bar stood at 4/5 when the tree fell.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/gathering/gathering.h"
#include "world/gathering/gathering_montage.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using aoc::world::axe_pay_delay_s;
using aoc::world::kAxeMontage;
using aoc::world::plan_gathering_montage;

int main() {
    // The probe's plan, loop for loop.
    const auto probed = plan_gathering_montage(7.3615f, kAxeMontage);
    assert(probed.loops == 5);
    assert(std::fabs(probed.rate - 0.9166f) < 1e-3f);
    assert(std::fabs(kAxeMontage.loop_end / probed.rate - 1.782f) < 2e-3f);
    // Its last hit: the fifth restart (+7.16 s measured, 7.128 planned) plus the hit at 0.8323 / rate.
    assert(std::fabs(probed.last_hit_s - 8.036) < 2e-3);

    // A planner authored as intended (Impact = the hit, loop end = the length) lands the last hit on Duration --
    // what the pickaxe and sickle montages do, and why stones and flowers fall with a full bar.
    const aoc::world::GatheringMontage intended{1.0f, 0.5f, 0.5f, 1.0f};
    const auto exact = plan_gathering_montage(9.5f, intended);
    assert(exact.loops == 10 && std::fabs(exact.rate - 1.0f) < 1e-6f && std::fabs(exact.last_hit_s - 9.5) < 1e-5);
    // x = 10.5 exactly: cvtss2si rounds half to even, floor 10 / ceiling 11 are equally near 1, the ceiling wins.
    assert(plan_gathering_montage(10.0f, intended).loops == 11);

    // The axe lands late for every Duration a tree has (adolescent 7.36, adult 14.72, ...), never more than a swing.
    for (float d : {2.0f, 3.6782f, 5.0f, 7.3564f, 10.0f, 14.7128f, 20.0f, 29.4256f}) {
        const auto plan = plan_gathering_montage(d, kAxeMontage);
        const double late = plan.last_hit_s - d;
        assert(late > 0.0 && late < 1.0);
        // Paid after the last hit, with the restarts' frames and the start's transit on top, within a tenth of a second.
        const double delay = axe_pay_delay_s(d);
        assert(delay > late && delay < late + 0.05 + 0.010 * plan.loops + 0.001);
    }
    // Harvest speed shortens the Duration the client is sent; the delay is that Duration's, so a faster harvest is
    // still paid at its own last hit (adult tree at 14.7128 vs the same tree at 25 % harvest speed).
    assert(std::fabs(axe_pay_delay_s(14.7128f) - axe_pay_delay_s(14.7128f / 1.25f)) < 1.0);
    assert(axe_pay_delay_s(0.0f) == 0.0);

    // Earned at Duration, paid at the last swing: an interrupt in between still pays (game_server_gathering.inl
    // interrupt_gathering / settle_due_harvest ask `earned`, the tick asks `due`).
    aoc::world::GatheringSession session;
    session.started_at = 100.0;
    session.node.duration_s = 7.3615;
    session.pay_after_s = axe_pay_delay_s(7.3615f);
    assert(!session.earned(107.3));
    assert(session.earned(107.4) && !session.due(107.4));
    assert(session.due(100.0 + 7.3615 + session.pay_after_s));

    std::puts("test_gathering_montage: OK");
}
