#pragma once
// What a creature's fight asks of it on one combat tick, before it chases or
// swings: who it is aimed at, and whether the whole-creature leash takes it
// home instead (docs/creature-leash.md).
//
// `NpcAggro` holds the hate map and picks a target out of it, `NpcLeash` asks
// retail's LeashTransition every tick, and the two only mean something
// together: the leash's "no valid target" trigger is only true of a creature
// that has *looked* for a target on the map it holds. The combat tick used to
// pick a target on a scanning pass alone, one tick in eight, and ask the leash
// every tick between them. With a target that was empty, lost or stale between
// two scans, the trigger armed on a map that had somebody on it and committed
// after 0.1 s -- shorter than the scans are apart -- and the creature walked
// away from a fight, healed to full and forgot it (review of the leash
// branch). Retail re-picks on every update: `AoCSTE_UpdateMostHated` sets
// `PrimaryTarget` to `GetMostHated()` each time it runs, and that returns
// nothing only when nobody on the map is eligible (protocol notes
// client_routine.txt:28,36; client_routine.txt:196). So the leash's trigger
// waits on a pick made from the hate map as it stands now.
//
// Nothing here knows about the wire or the design catalogs; `test_npc_fight_
// course` runs a synthetic fight through it with no server, and the combat
// tick (net/game_server/npc_attacks.inl) is its one caller.
#include "world/monster_definition.h"
#include "world/npc_aggro.h"
#include "world/npc_leash.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// Where one combat tick takes a creature that is not mid-swing.
enum class FightCourse {
    /// Aimed at `FightRead::who`: chase it or swing at it.
    Fight,
    /// Nobody on the map is worth fighting -- the map is empty, or everyone on
    /// it is a corpse or unseen -- and the leash's delay is still running: it
    /// stands where it is. Once the delay has run, the leash commits
    /// (`Leash`), through the point the fight began at, not a walk home to the
    /// placement.
    Stand,
    /// The leash has committed: walk to its point and reset on arrival
    /// (`NpcLeash::point`).
    Leash,
    /// A fight with no leash to take it home by: forget it and walk to the
    /// placement. A GM's `!calm` that found the creature mid-swing, and a fight
    /// nobody was ever on the map of (`FightRead`'s own note).
    WalkHome,
};

/// What a tick hands `read_fight` beyond the positional arguments: the
/// retail switches (config/creature-ai.json, docs/creature-ai.md). Every
/// default is the rule `read_fight` had before them.
struct FightReadOptions {
    /// How the target is picked (`ChooseRule`): retail's notice test, nobody
    /// new while the map holds somebody, the soft claim. Its own
    /// `notice_only_when_idle` decides step 3's noticing.
    ChooseRule choose;
    /// The unreachable clock has run its SecondsTryingToFindAPath: retail's
    /// fourth leash gate, `NpcLeash::tick`'s `nav_abuse` (step 4).
    bool nav_abuse = false;
    /// Where the fight's leash point is, when it is not where the creature
    /// stands as it begins: the placement, for a tree whose leash goes to its
    /// SpawnLocation (the bog brutes, `leash.tree_location`).
    std::optional<NpcLeashPoint> leash_point;
};

/// One tick's reading of a fight.
struct FightRead {
    FightCourse course = FightCourse::Stand;
    /// The target, for `FightCourse::Fight`; null for every other course. Points
    /// into the `contenders` the tick handed over.
    const Contender* who = nullptr;
    /// Step 5 of `read_fight`: the map never held anybody at a tick (a `WalkHome` that is not a `!calm`). The entry is no
    /// fight, so the creature's ambient stroll is not cancelled for it and it is not walked home; the caller drops the entry.
    /// False for every fight that held somebody and for a `!calm`.
    bool never_held = false;
};

/// One creature's fight, read once per combat tick while it is not mid-swing.
/// `leash_delay_seconds` is the LeashTransition's own Delay Task
/// (net/game_server/npc_movement.inl, `kLeashDelaySeconds`); `notice` is
/// whether a scanning tick puts somebody who walks into the aggro radius on
/// the map (`Hostility::starts`); `perceives` is the per-creature stealth test
/// `NpcAggro::choose` asks of a hate-map key.
///
/// In this order:
///
///  1. A committed leash is `Leash` and nothing else is asked: retail's
///     `SetIsLeashing(true)` cleared the target and its behaviour tick skips
///     the proximity scan for as long as the flag is set
///     (client_routine.txt:608), so nobody new goes on the map on the way home.
///  2. `!calm` on a creature that was mid-swing (`NpcFight::calming`) is
///     `WalkHome`, as it is for `!calm` at any other time.
///  3. A scanning tick picks the target with `NpcAggro::choose`, noticing who
///     walked into the radius. A tick between scans keeps the target it has --
///     but one that has stopped being somebody (logged out, dead, past the hate
///     map's own 16000 cm, unseen) or was never chosen, because a hit from
///     outside the aggro radius put the first entry on the map between two
///     scans, is picked again at once, from the map as it stands, without
///     noticing anyone new (`choose`'s `notice` false). Only a pick that finds
///     nobody leaves the creature without a target.
///  4. The leash is asked with that answer -- the target's place, or none --
///     and a `true` is `Leash`.
///  5. An empty map with no point recorded is `WalkHome`: the fight never had
///     anybody on its map at a tick, so there is nothing to leash from
///     (`NpcLeash::tick` answers false for it). One that had somebody and
///     lost them all is `Stand` until the delay has run and `Leash` after it,
///     never `WalkHome`: its fight is finished by the leash's own reset, which
///     is the only thing that gives back the health it lost.
///  6. No target is `Stand`; otherwise `Fight`.
///
/// The point a fight began at is recorded here, the first tick its map is
/// non-empty (`NpcLeash::begin_fight`), so that step 5 can tell the two apart
/// -- or the placement `options.leash_point` names.
///
/// `options` (above): with `options.choose.notice_only_when_idle`, step 3's
/// scan notices nobody while the map holds anybody (retail's
/// bIsOwnerInCombat, `notice.not_while_fighting`); `options.nav_abuse` is
/// handed to the leash in step 4.
FightRead read_fight(NpcAggro& aggro, NpcLeash& leash, uint64_t actor, const NpcIntelligence& temper,
                     double x_cm, double y_cm, double z_cm, const std::vector<Contender>& contenders,
                     NpcAggro::Clock::time_point now, bool scanning, bool notice,
                     const std::function<bool(const std::string&)>& perceives, double leash_delay_seconds,
                     const FightReadOptions& options = {});

}  // namespace aoc::world
