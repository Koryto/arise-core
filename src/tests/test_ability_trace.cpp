// The `[Ability]` lines (net/ability_trace.h): one fixed shape per use and
// per landed hit, which a script reads instead of the sentences.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/ability_trace.h"

#include <cassert>
#include <iostream>

int main() {
    using aoc::net::HitTrace;
    using aoc::net::UseTrace;

    UseTrace accepted{"Muffzz", 14, "Bard_Dance_Maddening", std::nullopt, "", "114 Mana", 25.0};
    assert(aoc::net::use_line(accepted) ==
           "[Ability] Muffzz use=14 Bard_Dance_Maddening accepted cost=114 Mana cd=25.0s");
    UseTrace free_use{"Muffzz", 3, "Bard_Misc_Fortissimo", std::nullopt, "", "", std::nullopt};
    assert(aoc::net::use_line(free_use) == "[Ability] Muffzz use=3 Bard_Misc_Fortissimo accepted");
    UseTrace refused{"Muffzz", 15, "Bard_Saga", aoc::abilities::Refusal::Cooldown, "71.2s, 0 of 1 charges", "",
                     std::nullopt};
    assert(aoc::net::use_line(refused) ==
           "[Ability] Muffzz use=15 Bard_Saga refused(cooldown) 71.2s, 0 of 1 charges");
    UseTrace no_mana{"Muffzz", 0, "Bard_Song_Hymn", aoc::abilities::Refusal::Cost, "", "", std::nullopt};
    assert(aoc::net::use_line(no_mana) == "[Ability] Muffzz use=0 Bard_Song_Hymn refused(cost)");

    HitTrace hit;
    hit.use = 14;
    hit.key = 2;
    hit.t = 1.3978;
    hit.hit = "Bard_Dance_Maddening_LingerTick";
    hit.target = "gm-2";
    hit.damage = 28;
    hit.added = {"Status_Shaken"};
    assert(aoc::net::hit_line(hit) ==
           "[Ability] use=14 key=2 t=1.40 hit=Bard_Dance_Maddening_LingerTick -> gm-2 dmg=28 effects+=Status_Shaken");
    HitTrace heal;
    heal.use = 9;
    heal.key = 1;
    heal.hit = "Bard_QuickWit_Apply";
    heal.target = "Muffzz";
    heal.heal = 50;
    heal.projectile = 2;
    heal.removed = {"Status_Demoralized"};
    assert(aoc::net::hit_line(heal) ==
           "[Ability] use=9 key=1 t=0.00 hit=Bard_QuickWit_Apply -> Muffzz heal=50 effects-=Status_Demoralized proj=2");
    HitTrace tick;
    tick.field = "Mage_MagmaField_LingeringField#7";
    tick.hit = "Mage_MagmaField_Tick";
    tick.target = "gm-1";
    tick.damage = 40;
    assert(aoc::net::hit_line(tick) ==
           "[Ability] field=Mage_MagmaField_LingeringField#7 use=0 key=0 t=0.00 hit=Mage_MagmaField_Tick -> gm-1 dmg=40");

    // What went on and what came off, once each, whatever the order.
    std::vector<std::string> added, removed;
    aoc::net::effects_changed({"Status_Chilled", "Bard_Pep"}, {"Bard_Pep", "Status_Shaken", "Status_Shaken"},
                              added, removed);
    assert((added == std::vector<std::string>{"Status_Shaken"}));
    assert((removed == std::vector<std::string>{"Status_Chilled"}));
    aoc::net::effects_changed({"A"}, {"A"}, added, removed);
    assert(added.empty() && removed.empty());

    // One use's cost, begun fresh for every use: a !cast series used to
    // carry each press's cost into the next accepted line.
    aoc::net::UseLedger ledger;
    ledger.begin(900000);
    ledger.paid(114, "Mana");
    assert(ledger.cost == "114 Mana");
    ledger.paid(5, "Stamina");
    assert(ledger.cost == "114 Mana+5 Stamina");
    // A use that lands nothing on its selection says where the selection
    // stood: before this, "out of reach" came with no distance and no side.
    assert(aoc::net::miss_line(14, "Mage_ConeOfCold", "gm-2", "out of reach", 12.34, -40.04)
           == "[Ability] use=14 Mage_ConeOfCold missed -> gm-2 (out of reach) dist=12.3m bearing=-40.0");

    // A hit taken back out of the queue because its target was gone before it
    // came due, in the same shape a landed hit has. This used to be a `debug`
    // count ("projectiles still in the air had nothing left to hit") while a
    // landing that came due into nothing warned, so one lost press read as
    // silent and another as noisy on a tenth of a second of timing, and a
    // reader could not tell "the target was gone" from "the hit was never
    // queued" (docs/bunny/combat-20261001-071614-analysis.md, F2).
    aoc::net::DroppedTrace dropped;
    dropped.use = 900001;
    dropped.key = 2;
    dropped.t = 0.35;
    dropped.ability = "WeaponCombo_Melee_1H_Sword_Pierace";
    dropped.target = "gm-2";
    dropped.shot = 0;
    dropped.shots = 6;
    assert(aoc::net::dropped_line(dropped) ==
           "[Ability] use=900001 key=2 t=0.35 dropped 1 of 6: "
           "WeaponCombo_Melee_1H_Sword_Pierace -> gm-2 (target gone before it landed)");
    // The second shot of the same volley, and a target the combatant table no
    // longer holds: `note_dropped_hit` names that one by its actor, the way
    // `land_hit`'s "found no such NPC" line does, because past that point
    // there is no name left to give.
    dropped.shot = 1;
    dropped.target = "0x5429e85d79830001";
    assert(aoc::net::dropped_line(dropped) ==
           "[Ability] use=900001 key=2 t=0.35 dropped 2 of 6: "
           "WeaponCombo_Melee_1H_Sword_Pierace -> 0x5429e85d79830001 (target gone before it landed)");
    // An ability the catalog cannot name is a `?`, never an empty gap, so the
    // line still reads as one record rather than two.
    dropped.ability.clear();
    dropped.shots = 1;
    dropped.shot = 0;
    dropped.target = "gm-7";
    assert(aoc::net::dropped_line(dropped) ==
           "[Ability] use=900001 key=2 t=0.35 dropped 1 of 1: ? -> gm-7 "
           "(target gone before it landed)");

    ledger.traced = true;
    ledger.begin(900001);
    assert(ledger.use == 900001 && ledger.cost.empty() && !ledger.traced);
    ledger.paid(114, "Mana");
    assert(ledger.cost == "114 Mana");

    std::cout << "ability trace: use and hit lines in their fixed shape\n";
    return 0;
}
