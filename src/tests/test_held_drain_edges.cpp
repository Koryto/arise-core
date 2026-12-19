// The three edges the ordinary held-drain test cannot see: a drain's two
// "already said" flags start unset, `find` (and `running`) on a const
// `HeldDrains` is the entry that is really running, and `moved` sums the three axes of the
// position and no fourth (abilities/held_drain.h).
#include "abilities/held_drain.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <cstddef>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

using namespace aoc::abilities;
using namespace std::chrono_literals;

namespace {
// The live log's `General_Sprint` and `General_Guard`, as the existing test
// has them. `HeldDrains` keeps them in a `std::map<uint64_t, HeldDrain>`
// (abilities/held_drain.h:144), so a tick that finds two of them due names
// them in ascending key order -- and `kGuard` is the smaller key: 0x62... is
// 0x0000621f69885678, about 1.7e14, where `kSprint` is 0x5429..., about
// 6.1e18.
constexpr uint64_t kSprint = 0x5429e658a60b0054ULL;   // General_Sprint
constexpr uint64_t kGuard = 0x621f69885678ULL;        // General_Guard
static_assert(kGuard < kSprint);

// Where the live log's Guard stood, to the half centimetre, so that the
// exact cases below are exact in binary too.
const std::array<double, 3> kHere{-782878.5, 624603.5, 15911.5};

// A position, and the double that follows it in memory.
//
// `moved` reads `from[axis]` and `to[axis]` for `axis < 3`, so nothing of a
// `Packed` past its three doubles is named by the code under test. What a
// fourth read would find one step further is `ghost` -- a number this test
// names, not whatever the machine happened to hold there. The static
// asserts pin the layout the read depends on: `ghost` starts exactly where
// the array ends.
struct Packed {
    std::array<double, 3> xyz;
    double ghost;
};
static_assert(sizeof(std::array<double, 3>) == 3 * sizeof(double));
static_assert(offsetof(Packed, ghost) == sizeof(std::array<double, 3>));

// The positions live in memory and are reached only through the pointers
// handed to `moved`. A stack-local aggregate read one step past its end by
// an inlined loop is at the compiler's discretion; a heap object handed to a
// function under test is not, and its `ghost` is the one written here.
const Packed* packed(std::array<double, 3> xyz, double ghost) {
    static std::vector<std::unique_ptr<Packed>> arena;
    arena.push_back(std::make_unique<Packed>(Packed{xyz, ghost}));
    return arena.back().get();
}
}  // namespace

int main() {
    const auto t0 = AnimationClock::time_point{} + 1h;   // any absolute moment

    // ---- Both "the log already said that" flags start unset ---------------
    //
    // `short_said` and `unpriced_said` are "once per drain": the first tick
    // that could not be paid, and the first tick whose cost had no entry, are
    // each said once and then never again. A drain that started with either
    // already set has spent its one line before the first tick, so the tick
    // that needs it is silent. A default-constructed `HeldDrain`, the one
    // `start` fills in and puts in the map, and every copy handed back -- the
    // one `start` replaces and the one `release` ends -- all carry the same
    // two flags, and all of them are false at the press.
    {
        HeldDrain fresh;
        assert(!fresh.short_said && !fresh.unpriced_said);
        assert(fresh.ability_id == 0 && fresh.instance == 0);
        assert(fresh.spent == 0 && fresh.charged == 0);

        HeldDrains drains;
        assert(!drains.start(kSprint, 7, t0));
        HeldDrain* running = drains.find(kSprint);
        assert(running && !running->unpriced_said && !running->short_said);
        assert(running->started == t0 && running->next_tick == t0 + 250ms);

        // Nothing in the module writes either flag, so a tick that came and
        // went has still said nothing: one charge, still nothing said.
        assert(drains.due(t0 + 250ms).size() == 1);
        running = drains.find(kSprint);
        assert(running && !running->unpriced_said && !running->short_said);
        assert(running->next_tick == t0 + 500ms);

        // A fresh press hands the old drain back: the flags it is handed back
        // with are the press's own, unset, and the new drain is unset too.
        const auto replaced = drains.start(kSprint, 8, t0 + 400ms);
        assert(replaced && replaced->instance == 7 && replaced->charged == 0);
        assert(!replaced->short_said && !replaced->unpriced_said);
        assert(replaced->started == t0 && replaced->next_tick == t0 + 500ms);
        running = drains.find(kSprint);
        assert(running && running->instance == 8 && !running->unpriced_said);
        assert(running->started == t0 + 400ms && running->next_tick == t0 + 650ms);

        // And the drain a release ends: nothing said on the way out either.
        const auto ended = drains.release(8);
        assert(ended && ended->instance == 8 && !ended->unpriced_said && !ended->short_said);
        assert(drains.empty());
    }

    // ---- `find` on a const `HeldDrains` -----------------------------------
    //
    // A const `HeldDrains` takes the const overload, and the two overloads
    // answer the same question the same way: the entry for an ability that
    // is running, and null for one that is not. The const one is reached
    // only by holding a const reference, which the ordinary test never does,
    // so nothing else stands between the two and the answer.
    {
        HeldDrains drains;
        drains.start(kSprint, 7, t0);
        drains.start(kGuard, 9, t0 + 100ms);
        assert(drains.due(t0 + 250ms).size() == 1);

        HeldDrain* live = drains.find(kSprint);
        assert(live);
        live->spent = 1.25;
        live->charged = 1;

        const HeldDrains& still = drains;
        const HeldDrain* found = still.find(kSprint);
        assert(found);                                  // the drain that is running
        assert(found == live);                           // the same entry, not a copy
        assert(found->ability_id == kSprint && found->instance == 7);
        assert(found->started == t0 && found->next_tick == t0 + 500ms);
        assert(found->spent == 1.25 && found->charged == 1);
        assert(!found->short_said && !found->unpriced_said);

        const HeldDrain* other = still.find(kGuard);
        assert(other && other->instance == 9);
        assert(other->started == t0 + 100ms && other->next_tick == t0 + 350ms);
        assert(other != found);

        // An ability that is not draining: the end of the map is not an entry.
        assert(still.find(0x1111222233334444ULL) == nullptr);
        assert(still.find(0) == nullptr);

        // Looking changed nothing: the same two drains, their clocks where
        // the const look left them.
        assert(still.size() == 2 && !still.empty());

        // `running` names both, in key order -- what `GameServer::end_drains`
        // walks when a rider gets on a mount (issue #163) -- and naming them
        // takes nothing out.
        assert((still.running() == std::vector<uint64_t>{kGuard, kSprint}));
        assert(still.size() == 2);
        assert(HeldDrains{}.running().empty());

        // The const look left both clocks where they were, so at 500 ms
        // Sprint (due at 500) and Guard (due at 350) are both due: two
        // charges, in ascending key order -- Guard, whose id is the smaller
        // one, first -- and each clock one tick further on.
        const auto both = drains.due(t0 + 500ms);
        assert(both.size() == 2);
        assert(both[0] == kGuard && both[1] == kSprint);
        assert(drains.find(kSprint)->charged == 1 && drains.find(kSprint)->next_tick == t0 + 750ms);
        assert(drains.find(kGuard)->charged == 0 && drains.find(kGuard)->next_tick == t0 + 600ms);
        assert(drains.due(t0 + 599ms).empty());
    }

    // ---- `moved` sums three axes and not a fourth -------------------------
    //
    // `kMovedCm` is a centimetre and the sum is squared over "the three axes
    // of `net::CharacterPosition`", so the answer is a comparison of a sum
    // of three squared differences against 1.0. A fourth axis read one step
    // past the array is not zero: it is the `ghost` that stands there, and it
    // is squared into the same sum, so it can turn a standing character's two
    // identical positions into a step. The ghosts below are hundreds of
    // centimetres from each other, so a fourth read adds a squared distance
    // of 250000 to a sum that is under one.
    {
        // Two identical positions: 0.0 cm on every axis, which is not
        // further than a centimetre -- and 0.0 - 500.0 = -500 on a fourth
        // axis, which is.
        const Packed* stood = packed(std::array<double, 3>(kHere), 0.0);
        const Packed* also = packed(std::array<double, 3>(kHere), 500.0);
        assert(!moved(stood->xyz, also->xyz));
        assert(!moved(also->xyz, stood->xyz));   // the other way round: still not

        // Rounding on one axis, 0.9 cm, is 0.81 squared: not further.
        const Packed* rounding = packed(std::array<double, 3>{kHere[0] + 0.9, kHere[1], kHere[2]}, -500.0);
        assert(!moved(stood->xyz, rounding->xyz));

        // Exactly a centimetre is not further than a centimetre
        // (`squared > kMovedCm * kMovedCm`): 1.0 > 1.0 is false.
        const Packed* exactly = packed(std::array<double, 3>{kHere[0], kHere[1], kHere[2] + 1.0}, 700.0);
        assert(!moved(stood->xyz, exactly->xyz));

        // 0.7 on each of two axes is 0.98: under, and so not a step.
        const Packed* diagonal = packed(std::array<double, 3>{kHere[0] + 0.7, kHere[1] + 0.7, kHere[2]}, 900.0);
        assert(!moved(stood->xyz, diagonal->xyz));

        // A centimetre and a half on one axis is: 2.25 squared, over.
        const Packed* stride = packed(std::array<double, 3>{kHere[0] + 1.5, kHere[1], kHere[2]}, 1100.0);
        assert(moved(stood->xyz, stride->xyz));
        assert(moved(stride->xyz, stood->xyz));

        // The same three axes through `follow_move`, which decides a move by
        // this and nothing else: a rounding step follows the position and
        // does not stamp `last_moved_at`, a real one stamps it.
        std::optional<std::array<double, 3>> at;
        auto moved_at = AnimationClock::time_point{};
        const Packed* first = packed(std::array<double, 3>(kHere), 1200.0);
        follow_move(at, moved_at, first->xyz, t0);
        assert(at == first->xyz && moved_at == AnimationClock::time_point{});
        const Packed* nudged =
            packed(std::array<double, 3>{kHere[0] + 0.8, kHere[1], kHere[2]}, 1300.0);
        follow_move(at, moved_at, nudged->xyz, t0 + 30ms);
        assert(at == nudged->xyz && moved_at == AnimationClock::time_point{});
        // The last walk is one that went somewhere: 250 cm on the third axis
        // alone. Its first two axes are copied from `nudged` rather than
        // written as decimals, so the two positions are bit-identical there
        // (0.8 is not a representable double) and the third axis is the only
        // difference between them.
        std::array<double, 3> far = nudged->xyz;
        far[2] = kHere[2] + 250.0;
        const Packed* walked = packed(std::array<double, 3>(far), 1400.0);
        assert(moved(nudged->xyz, walked->xyz));
        follow_move(at, moved_at, walked->xyz, t0 + 60ms);
        assert(at == walked->xyz && moved_at == t0 + 60ms);
    }

    std::cout << "test_held_drain_edges: a drain's two log flags start unset and stay unset"
                 " until the log says them, the const find is the running entry and null for"
                 " anything else, and moved() is three axes of squared distance against one"
                 " centimetre\n";
    return 0;
}
