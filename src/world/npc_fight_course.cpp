#include "world/npc_fight_course.h"

#include <algorithm>

namespace aoc::world {

FightRead read_fight(NpcAggro& aggro, NpcLeash& leash, uint64_t actor, const NpcIntelligence& temper,
                     double x_cm, double y_cm, double z_cm, const std::vector<Contender>& contenders,
                     NpcAggro::Clock::time_point now, bool scanning, bool notice,
                     const std::function<bool(const std::string&)>& perceives, double leash_delay_seconds,
                     const FightReadOptions& options) {
    // 1. Committed: the walk home is all that is left to ask of it, and
    // nobody new is noticed while it goes. Its map is still pruned
    // (`NpcAggro::prune`): whoever it left far behind is out of combat.
    if (leash.leashing(actor)) {
        aggro.prune(actor, temper, x_cm, y_cm, z_cm, contenders);
        return {FightCourse::Leash, nullptr};
    }
    auto& fight = aggro.fight(actor);
    // 2. `!calm` asked mid-swing, finished now that the swing is over.
    if (fight.calming) return {FightCourse::WalkHome, nullptr};
    // Where this fight began, retail's `AoCSTT_SaveLeashLocation`: the first
    // tick anybody is on the map, kept until the walk it starts arrives --
    // or the placement, for a tree whose leash goes back to its spawn.
    if (!fight.hate.empty()) {
        if (options.leash_point)
            leash.begin_fight(actor, options.leash_point->x_cm, options.leash_point->y_cm, options.leash_point->z_cm);
        else
            leash.begin_fight(actor, x_cm, y_cm, z_cm);
    }

    // Somebody the creature can fight right now: in the world, alive, inside
    // the hate map's own reach -- what `NpcAggro::choose` keeps on the map --
    // and not hidden from it by their stealth. Retail's `PrimaryTarget` being
    // a valid object comes to this here.
    const auto usable = [&](const std::string& key) -> const Contender* {
        if (key.empty()) return nullptr;
        const auto who = std::find_if(contenders.begin(), contenders.end(),
                                      [&](const Contender& one) { return one.key == key; });
        return who != contenders.end() && who->alive && NpcAggro::within_hate_reach(x_cm, y_cm, z_cm, *who) &&
                       perceives(key)
                   ? &*who
                   : nullptr;
    };

    // 3. Who it is aimed at: picked on a scanning tick, held between them --
    // unless what is held no longer counts, or was never picked, in which
    // case it is picked again from the map as it stands, at once. Noticing
    // on a scan is the caller's `notice`; under the retail rule
    // (`ChooseRule::notice_only_when_idle`) `choose` notices nobody while the
    // map holds anybody.
    // A taunt whose lock has run out ends here, on whichever tick it
    // runs out, and the map picks again at once -- noticing nobody new
    // off a scan (docs/game/threat.md 4; `NpcAggro::expire_taunt`).
    const bool taunt_ended = aggro.expire_taunt(actor, now);
    std::string target = fight.target;
    if (scanning || taunt_ended)
        target = aggro.choose(actor, temper, x_cm, y_cm, z_cm, contenders, now, scanning && notice, &perceives,
                              NpcAggro::kHateEntryPruneCm, options.choose);
    const Contender* who = usable(target);
    if (!who && !scanning) {
        target = aggro.choose(actor, temper, x_cm, y_cm, z_cm, contenders, now, false, &perceives,
                              NpcAggro::kHateEntryPruneCm, options.choose);
        who = usable(target);
    }

    // 4. The leash, asked of that answer -- and of the unreachable clock.
    const NpcLeashPoint target_point{who ? who->x_cm : 0.0, who ? who->y_cm : 0.0, who ? who->z_cm : 0.0};
    if (leash.tick(actor, NpcLeashRule{temper.leash_distance_cm, leash_delay_seconds}, x_cm, y_cm, z_cm,
                   who ? &target_point : nullptr, now, options.nav_abuse))
        return {FightCourse::Leash, nullptr};
    // 5. Nothing to leash from: the map never had anybody on it at a tick.
    if (fight.hate.empty() && !leash.point(actor)) return {FightCourse::WalkHome, nullptr, true};
    // 6.
    if (!who) return {FightCourse::Stand, nullptr};
    return {FightCourse::Fight, who};
}

}  // namespace aoc::world
