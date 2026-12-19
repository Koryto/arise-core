#pragma once
// Whether and how a whole creature leashes (docs/creature-leash.md).
//
// Retail's `UAIIntelligenceComponent` keeps one `LeashLocation` and one
// `bIsLeashing` per creature (client type layout
// client type layout), set once when its fight starts
// (`AoCSTT_SaveLeashLocation`, protocol notes) and asked
// every tick by the StateTree's own LeashTransition state -- the creature's
// own distance from that point, its distance from its target, or no target
// at all (ST_Goblin, ST_Wolf, ST_Bear, ST_Guard_Soldier: the Drive's
// Population export, docs/creature-leash.md). That is a question about the
// whole creature, asked once a tick, not a per-player prune of the hate map
// -- which is what `NpcAggro::within_leash` did before this file existed,
// and why it is gone (`NpcAggro::within_hate_reach` is what is left of it,
// world/npc_aggro.h).
//
// Nothing here knows about the wire, the design catalogs or the hate map
// itself: `test_npc_leash` runs it with no server at all, the same promise
// npc_aggro.h and npc_walk.h make. What the caller does with a `true` from
// `tick` -- walk to `point()`, and once there, heal, forget the hate map and
// face the placement's own way -- is `net/game_server/npc_movement.inl`'s,
// the way a swing's damage is `NpcAggro`'s caller's.
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>

namespace aoc::world {

/// Where a creature's own fight began. Retail's own point is its capsule
/// base plus 10 cm (protocol-ref); this server has no capsule base
/// independent of a creature's standing height (world/standing_height.h), so
/// it is the creature's own position at that moment, unadjusted.
struct NpcLeashPoint {
    double x_cm = 0, y_cm = 0, z_cm = 0;
};

/// What decides one creature's own leash, read off its class.
struct NpcLeashRule {
    double leash_distance_cm = 0;   // IntelligenceComponent.LeashDistance
    // The Delay Task the class's own LeashTransition waits out before leaving
    // Combat for Leash: its StateTree plan's (`leash_rule`, below) -- ST_Goblin
    // 0.1 s, ST_Bandit_Raider_NoAccumulator 1.0 s, ST_Wolf, ST_Bear and
    // ST_Skeleton none -- or the goblin's own 0.1 s for a class with no plan.
    double delay_seconds = 0;
};

/// The legacy delay every class waited before the plans were read: ST_Goblin's
/// own 0.1 s (the Drive's Population export), and what a class with no plan
/// still waits (`leash.tree_delay` off, or no plan).
inline constexpr double kLegacyLeashDelaySeconds = 0.1;

struct NpcPlanLeash;   // world/creature_ai_records.h

/// A class's leash rule: `leash_distance_cm` (its LeashDistance, any cap
/// already applied), and its plan's own delay when `tree_delay` is on and it
/// has a plan with a leash, else `kLegacyLeashDelaySeconds`.
NpcLeashRule leash_rule(double leash_distance_cm, const NpcPlanLeash* plan, bool tree_delay);

/// Resolves a population-asset `LeashRadius` override (`design/population-placements.json`
/// `leash_radius_overrides`) against the server's tuning (`leash.spawn_override`,
/// `leash.min_spawn_override_cm`). Returns `override_cm` when `spawn_override` is enabled,
/// `override_cm` is present and finite, and either `min_spawn_override_cm <= 0` (no floor,
/// strict retail) or `*override_cm >= min_spawn_override_cm`; otherwise `std::nullopt` so
/// the creature falls back to its class's `LeashDistance` (`NPCPawn` 14000 cm).
std::optional<double> resolve_spawn_leash_radius_cm(std::optional<double> override_cm,
                                                    bool spawn_override,
                                                    double min_spawn_override_cm);

/// Which trigger a committed leash committed on, for the log: the first of
/// the four that held at the moment the delay ran out.
enum class LeashCause {
    None,         // not committed
    PastPoint,    // the creature is past `LeashDistance` from its point
    PastTarget,   // its target is past `LeashDistance` from it
    NoTarget,     // nobody left to fight: everyone on its map gone, or evaded
    NavAbuse,     // it could not reach its target for SecondsTryingToFindAPath
};

/// One creature's own leash: the point its fight began at, and whether it
/// has committed to walking back to it.
class NpcLeash {
public:
    using Clock = std::chrono::steady_clock;

    /// Where this fight began, kept from the first call for this actor until
    /// `forget` -- retail's own `AoCSTT_SaveLeashLocation`, which a
    /// creature's Aggroed state runs once on the way in from Idle and does
    /// not run again while the fight it started stays open ("a leash
    /// location that is not zero is kept", protocol-ref). A later call
    /// for the same actor is a no-op: the point does not move because a
    /// chase, or a new attacker, took the creature somewhere else.
    void begin_fight(uint64_t actor, double x_cm, double y_cm, double z_cm);

    /// Retail's four triggers (docs/creature-leash.md): the creature's own
    /// distance from its leash point, its distance from `target` (`nullptr`
    /// for none), no target at all, and `nav_abuse` --
    /// `AoCSTC_NavAbuseCheck`'s partial-path timer, whose stand-in is the
    /// unreachable clock (world/npc_evade.h): the caller says whether it has
    /// run its five seconds (`leash.nav_abuse_leashes`). It is one of the
    /// LeashTransition's four OR'd gates in every tree surveyed, so the whole
    /// creature leashes, not one target dropped.
    ///
    /// A trigger has to hold for `rule.delay_seconds` running -- the
    /// LeashTransition's own Delay Task -- before this returns true, and it
    /// forgets a partial wait the moment a tick finds nothing triggering, so
    /// a target who steps back into reach during the delay is not abandoned
    /// over it. Once true, stays true until `forget`, whatever `target` does
    /// meanwhile: retail's own `SetIsLeashing(true)` already clears
    /// `PrimaryTarget` (protocol-ref), so the tree is not asking this
    /// question again either, and nor is this.
    ///
    /// False, with nothing recorded, for an actor `begin_fight` was never
    /// called for: nothing to leash from.
    bool tick(uint64_t actor, const NpcLeashRule& rule, double npc_x, double npc_y, double npc_z,
              const NpcLeashPoint* target, Clock::time_point now, bool nav_abuse = false);

    /// Whether `tick` has already returned true for this actor and `forget`
    /// has not run since.
    bool leashing(uint64_t actor) const;

    /// The point `begin_fight` recorded, or `nullptr` for an actor with none.
    const NpcLeashPoint* point(uint64_t actor) const;

    /// Why a committed leash committed; `None` before it has, and after
    /// `forget`.
    LeashCause cause(uint64_t actor) const;

    /// Forgotten outright: the walk has arrived (retail's own Idle-enter
    /// `bEmptyLeashLocation`, protocol-ref) or the creature died or was
    /// despawned, the same moments `NpcAggro::forget` is called for it. A
    /// later `begin_fight` starts a fresh point and a fresh delay.
    void forget(uint64_t actor);

private:
    struct Entry {
        NpcLeashPoint point;
        bool leashing = false;
        bool triggered = false;
        Clock::time_point triggered_since{};
        LeashCause cause = LeashCause::None;
    };
    std::map<uint64_t, Entry> entries_;
};

}  // namespace aoc::world
