// Reach and noticing with the floors between a creature and a player
// counted (world/npc_aggro.h; docs/creature-ai.md): retail's own
// `IsWithinReach` measures the height between the two capsule bases as well
// as the flat distance, so a player on a ledge over a goblin is out of its
// swing; a player the caller marks unnoticeable (in the air, or on a mount
// flying, swimming or falling: world/contender_ground.h, or a GM with
// `!unnoticed` on) is not, though a creature that already hates them keeps
// them; and a player the creature evaded is dropped and not noticed again for
// a while, though a blow still puts them back.
#undef NDEBUG
#include "world/npc_aggro.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <vector>

using aoc::world::Blow;
using aoc::world::Contender;
using aoc::world::NpcAggro;
using aoc::world::NpcIntelligence;
using Clock = std::chrono::steady_clock;

namespace {

Contender at(const char* key, double x, double floor) {
    Contender one{key, x, 0, floor + 98, true};
    one.floor_cm = floor;
    return one;
}

NpcIntelligence goblin() {
    NpcIntelligence temper;
    temper.read = true;
    temper.aggro_radius_cm = 2000;
    temper.leash_distance_cm = 14000;
    temper.sight_vertical_cm = 650;
    temper.threat_cooldown_seconds = 2;
    return temper;
}

}  // namespace

int main() {
    constexpr uint64_t kGoblin = 0x3000;
    const auto now = Clock::now();
    {
        // On one floor it is the flat test to the centimetre.
        const double floor = 5000;
        for (const double x : {199.0, 200.0, 201.0}) {
            const auto who = at("p", x, floor);
            assert(NpcAggro::within_reach_3d(0, 0, floor, 200, who) == NpcAggro::within_reach(0, 0, 200, who));
        }
        assert(NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 200, floor)));
        assert(!NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 201, floor)));
        // 300 cm up, 50 cm off on the flat: out of a 250 cm reach.
        assert(!NpcAggro::within_reach_3d(0, 0, floor, 250, at("p", 50, floor + 300)));
        // 150 flat, 150 up: 212 cm, in.
        assert(NpcAggro::within_reach_3d(0, 0, floor, 250, at("p", 150, floor + 150)));
        // A floor not known, either side: the flat test.
        Contender unknown{"p", 50, 0, floor + 400, true};
        assert(NpcAggro::within_reach_3d(0, 0, floor, 250, unknown));
        assert(NpcAggro::within_reach_3d(0, 0, std::nullopt, 250, at("p", 50, floor + 400)));
        // The slack: that much of the height is not counted.
        assert(!NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 160, floor + 150)));
        assert(NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 160, floor + 150), 50));
        // A placement's slack counts upward only: its real floor may be
        // higher than its z says, never lower. 150 up comes within it; 150
        // down does not.
        assert(NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 160, floor + 150), 0, 50));
        assert(!NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 160, floor - 150), 0, 50));
        assert(NpcAggro::within_reach_3d(0, 0, floor, 200, at("p", 160, floor - 150), 50, 0));
        std::printf("  [ok] reach in three dimensions: the flat test on one floor, the height counted off it\n");
    }
    {
        // A blow falls: with the creature's floor given, it misses a player
        // 400 cm up and lands on one on its own floor.
        for (const double up : {0.0, 400.0}) {
            NpcAggro aggro;
            const std::vector<Contender> world{at("p", 100, 5000 + up)};
            assert(aggro.begin_swing(kGoblin, "p", {0.1}, 0.5, now));
            const auto strike = aggro.strike(kGoblin, now + std::chrono::milliseconds(200), 0, 0, 200, world, 5000.0);
            assert(strike && strike->blow == (up == 0 ? Blow::Lands : Blow::Misses));
        }
        // Without it, as before: the flat test.
        NpcAggro aggro;
        const std::vector<Contender> world{at("p", 100, 5400)};
        assert(aggro.begin_swing(kGoblin, "p", {0.1}, 0.5, now));
        const auto strike = aggro.strike(kGoblin, now + std::chrono::milliseconds(200), 0, 0, 200, world);
        assert(strike && strike->blow == Blow::Lands);
        std::printf("  [ok] a blow misses a player on a ledge over it and lands on its own floor\n");
    }
    {
        // An unnoticeable contender -- in the air past a jump, on a mount
        // flying, swimming or falling past the grace, or a GM with
        // `!unnoticed` on -- is not noticed inside the radius, by `notices`
        // or by `choose`, which is what the creature's tick asks: nobody
        // lands on the map. The same contender not marked is.
        NpcAggro aggro;
        auto rider = at("p", 300, 5000);
        assert(aggro.notices(goblin(), 0, 0, 5098, rider));
        rider.unnoticeable = true;
        assert(!aggro.notices(goblin(), 0, 0, 5098, rider));
        assert(aggro.choose(kGoblin, goblin(), 0, 0, 5098, {rider}, now).empty());
        assert(!aggro.hated_by_any("p"));
        rider.unnoticeable = false;
        assert(aggro.choose(kGoblin, goblin(), 0, 0, 5098, {rider}, now) == "p");
        assert(aggro.hated_by_any("p"));
        std::printf("  [ok] an unnoticeable contender is not noticed\n");
    }
    {
        // A creature that already hates them keeps them: the mark changes who
        // is noticed, not who is hated (`forget_player` is what lets a
        // creature go of somebody; `!unnoticed` calls it).
        NpcAggro aggro;
        auto rider = at("p", 300, 5000);
        assert(aggro.choose(kGoblin, goblin(), 0, 0, 5098, {rider}, now) == "p");
        rider.unnoticeable = true;
        assert(aggro.choose(kGoblin, goblin(), 0, 0, 5098, {rider}, now + std::chrono::seconds(1)) == "p");
        assert(aggro.find(kGoblin)->hate.count("p") && aggro.hated_by_any("p"));
        std::printf("  [ok] a creature already fighting an unnoticeable contender keeps fighting them\n");
    }
    {
        // drop_target: the entry goes, the target and a taunt's hold on them
        // are cleared, and the swing aimed at them lands on nobody.
        NpcAggro aggro;
        aggro.add_hate(kGoblin, "p", 10, 10, now);
        aggro.add_hate(kGoblin, "q", 5, 5, now);
        aggro.taunt(kGoblin, "p", now, now + std::chrono::seconds(8));
        assert(aggro.begin_swing(kGoblin, "p", {0.1}, 0.5, now));
        aggro.drop_target(kGoblin, "p");
        const auto* fight = aggro.find(kGoblin);
        assert(fight && !fight->hate.count("p") && fight->hate.count("q"));
        assert(fight->target.empty() && fight->forced.empty() && fight->struck.empty());
        assert(fight->lands_at.empty());
        std::printf("  [ok] drop_target takes one player off, with the swing aimed at them\n");
    }
    {
        // ignore_noticing: not noticed until the deadline, through a
        // `forget` (the leash's reset), cleared by `forget_ignores`; a blow
        // still puts them back on the map.
        NpcAggro aggro;
        const auto temper = goblin();
        const std::vector<Contender> world{at("p", 300, 5000)};
        aggro.ignore_noticing(kGoblin, "p", now + std::chrono::seconds(15));
        aggro.choose(kGoblin, temper, 0, 0, 5098, world, now + std::chrono::seconds(1));
        assert(!aggro.find(kGoblin) || !aggro.find(kGoblin)->hate.count("p"));
        aggro.forget(kGoblin);
        assert(aggro.noticing_ignored(kGoblin, "p", now + std::chrono::seconds(14)));
        aggro.choose(kGoblin, temper, 0, 0, 5098, world, now + std::chrono::seconds(14));
        assert(!aggro.find(kGoblin)->hate.count("p"));
        aggro.add_hate(kGoblin, "p", 3, 3, now + std::chrono::seconds(14));
        assert(aggro.find(kGoblin)->hate.count("p"));
        aggro.forget(kGoblin);
        assert(!aggro.noticing_ignored(kGoblin, "p", now + std::chrono::seconds(16)));
        aggro.choose(kGoblin, temper, 0, 0, 5098, world, now + std::chrono::seconds(16));
        assert(aggro.find(kGoblin)->hate.count("p"));
        aggro.ignore_noticing(kGoblin, "p", now + std::chrono::seconds(100));
        aggro.forget_ignores(kGoblin);
        assert(!aggro.noticing_ignored(kGoblin, "p", now + std::chrono::seconds(17)));
        std::printf("  [ok] an evaded player is not noticed until the deadline, through a forget; a blow re-adds\n");
    }
    {
        // Phase Out's drop-aggro house rule (`drop_aggro`, Keith, 2026-10-14):
        // every creature holding the caster drops them (`drop_target`) and
        // ignores them for the effect's own duration (`ignore_noticing`,
        // proved above), the same as an evade; what it returns is the
        // creature's own best guess of who it fights next, for the caller's
        // log. One creature still has somebody left -- its own next pick --
        // the other had only the caster and resets.
        NpcAggro aggro;
        aggro.add_hate(kGoblin, "caster", 10, 10, now);
        aggro.add_hate(kGoblin, "ally", 40, 40, now);       // already out-hates the caster
        aggro.add_hate(kGoblin + 1, "caster", 5, 5, now);   // this one holds only the caster
        assert((aggro.holding("caster") == std::vector<uint64_t>{kGoblin, kGoblin + 1}));
        const auto until = now + std::chrono::seconds(4);
        assert(aggro.drop_aggro(kGoblin, "caster", now, until) == "ally");
        assert(aggro.drop_aggro(kGoblin + 1, "caster", now, until).empty());
        assert(!aggro.find(kGoblin)->hate.count("caster") && aggro.find(kGoblin)->hate.count("ally"));
        assert(aggro.find(kGoblin + 1)->hate.empty());
        // Not noticed again before `until`; a blow still puts it back
        // (`add_hate` asks nothing of `ignore_noticing`, the same as any
        // evade).
        assert(aggro.noticing_ignored(kGoblin, "caster", now + std::chrono::seconds(3)));
        assert(!aggro.noticing_ignored(kGoblin, "caster", until));
        aggro.add_hate(kGoblin, "caster", 1, 1, now);
        assert(aggro.find(kGoblin)->hate.count("caster"));
        std::printf("  [ok] Phase Out drops the caster off every creature's map: one keeps its other target, "
                    "the other resets\n");
    }
    {
        // A taunt's forced target survives the caster's own drop: it is read
        // back over the hate map's own rank, the way `choose` would hold it
        // too (above the caster's own threat, which does not even enter
        // here since only its removal is asked).
        NpcAggro aggro;
        aggro.add_hate(kGoblin, "caster", 10, 10, now);
        aggro.add_hate(kGoblin, "tank", 1, 1, now);
        aggro.taunt(kGoblin, "tank", now, now + std::chrono::seconds(8));
        assert(aggro.drop_aggro(kGoblin, "caster", now, now + std::chrono::seconds(4)) == "tank");
        std::printf("  [ok] a taunt's hold survives the caster's own drop\n");
    }
    std::printf("test_npc_aggro_3d: ok\n");
    return 0;
}
