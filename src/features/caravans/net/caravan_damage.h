#pragma once
// ============================================================================
//  features/caravans/net/caravan_damage.h
//
//  A wagon that can be hurt and killed, as a component (docs/caravans-kill.md; the wire is CaravanDeathCodec's, held bit for bit against the two retail kills L and A by test_caravan_death_codec). It holds the
//  wagon's BODY in the combat world, its ALIGNMENTS for the question "who may hit it", and the STATE MACHINE of a wagon that is being killed. It holds nothing of the server: no GameServer, no sockets, no clock -- the
//  wagon is an opaque key (CaravanService::event_key, as CaravanEvent's), every time is handed in, and everything that leaves is a call on ICaravanDamageSink, so that two services in two processes never share a wagon.
//  CaravanService owns a CaravanDamage and implements ICaravanDamageSink (features/caravans/net/caravan_service.h). It stands the body in the combat world through ICaravanSink::body_stood; GameServer's roads for a strike call `CaravanService::hit` after the strike
//  (`GameServer::wagon_struck`, docs/caravans.md "Hitting the wagon") and `pair_permissions` answers for the wagon from `side`.
//
//  THE BODY (`body`). The wagon takes hits as a TRAINING DUMMY of the combat world (`NpcPlacement::dummy`): no grudge (net/game_server/npc_attacks.inl, `blame`'s dummy branch), no AI (the pass skips a dummy), no regeneration
//  (world/npc_regen.h `regenerates`), no death burst, and only its SPAWN health is special -- game_server.cpp's `fought.dummy` line and the `dummy` branch of the spawn set the training dummy's own, and `NpcCombatWorld::add`
//  does not, so the placement's health stays the wagon's. Respawn 0: a dead wagon never stands up. Its stats, combat, ability and floating-text guids are ZERO: those are the gates of `replicate_npc_health`, `kill_npc` (features/combat/net/game_server_combat.cpp) and
//  the effect sends, and a body with a zero guid is sent none of it. That is what keeps a 2-item NPC stat array from reaching a client that holds the wagon's 11
//  (the open's StatRepInt32EveryoneProxy), which it would WIPE. What it does carry is `capsule_guid`: `confirm_hit` (features/combat/net/game_server_combat.cpp) returns without a hit confirmation for a body that has none, and the
//  confirmation names the wagon's TrailerTargetCollision box -- `0x61ffecff551d6ff0 ^ (actor << 1)` -- not the actor (docs/caravans-kill.md P1, PROVEN in both captures). No field is added to NpcCombatant.
//  Health and MaxHealth are the wagon's own `CaravanStats` (BasicCaravan::stats(): one unit with the wire's Health and the damage, plain f32 HP, docs/caravans-kill.md section 7), never retyped here. The body is registered at the MaxHealth and stood at the Health the wagon has now (`WagonBody::health`, `stand_in`), so that a body stood again --
//  after a blow the service refused (a turn-in whose outcome was unknown) had beaten the old one down -- is exactly as hurt as the wagon is, which a blow that was refused did not make it.
//  The body's reach is 450 cm (`kBodyRadiusCm`): in CL439850 (`ABaseTrailerVehicle` `protocol-ref`, `CreateTrailerCollisionBox` `protocol-ref`), the wagon's actor location is the horse root while `TrailerTargetCollision` (`ECC_Targeting = ECR_Block`, `ECC_Weapon = ECR_Overlap`) spans `TrailerCollisionExtent` `{280, 180, 200}` behind it (`Killed_Other_Players` retail melee hits land at 415..651 cm).
//
//  THE ALIGNMENTS. A wagon's are the open's own list (CaravanOpenCodec::alignments: Instigator, and Event_Defender with the quest's instance while its event is on) and the component keeps no copy: `alignment_block`
//  writes that list and the permission question reads it, so the two cannot drift. An Attacker of the same event may harm it (Event_Attacker / Event_Defender is Event_Enemy, Harm: design/character-relationships.json:189-232);
//  a Defender of it has Event_Ally (Help); another event's Attacker meets it on no instance, and an outsider or a wagon with no event has no relationship at all, which permits nothing
//  (world/relationships.h `RelationshipAnswer::permits`). Only the instance comparison is the catalog's own (RelationshipCatalog::resolve, relationships.cpp `meets`); test_caravan_damage asks it of the real catalog.
//  `side` is that list as a RelationshipSide, with the instances set -- an Attacker of ANOTHER event must meet the wagon on no instance -- and no context: it is the one the server's `pair_permissions` and the tests build the wagon's
//  side from.
//
//  THE STATE MACHINE, per wagon, in this order and no other:
//    Standing   -- `hit` reports the Health the body has now. A hit that takes some puts the wagon in combat (the one that does it is told to the sink as such: it carries the combat state and the halved
//                  Caravan_MoveSpeed with the Health) and, in combat or not, restarts the combat timer (see below); a Health of 0 is the death.
//    Killed     -- the death tick went out (`ICaravanDamageSink::killed`, once: a dead wagon takes no further hit). `kCrateDelaySeconds` later `step` asks the sink for the failure tick.
//    CratesDown -- the failure tick went out: the crates are on the ground, the event is over, FadeStart went out with it. At `close_at` the wagon is closed and forgotten.
//  A close is only ever made from CratesDown, a wagon whose crates are not down is never closed, and an unknown wagon is nothing.
//
//  THE STATS KEY CHAIN IS NOT HERE. A wagon's public stat array is kept per VIEW (CaravanViews::View::stats_key, bumped by CaravanService::reconcile_boost for the speed boost and by whatever tells a view of a hit): a client holds
//  ONE chain for that array, so a second chain here would put the boost's keys and the hits' out of step. The sink hears WHAT changed (Health, whether it is the first hit, the death, the end of the combat), and the service
//  writes it to each view on that view's key: `array_key` = the view's key + the items changed, `base_key` = the view's key (`reconcile_boost` builds the items with CaravanDeathCodec::health_item and move_speed_item and writes them with CaravanBoostCodec::public_change; the death's is CaravanDeathCodec::stats). A view opened late is opened at the
//  open's own key 24 with the Health the wagon has now (`State::health`), as every open is.
//
//  SERVER CHOICES, not findings -- the user did not decide them and no capture fixes them (docs/caravans-kill.md section 7):
//    * the crate delay, `kCrateDelaySeconds`: 0.96 s after the death. Measured 962.96 ms (L) and 431.64 ms (A) from the lethal 171 to the crate's first packet; why they differ is NOT ANSWERED, and 1.0 s lies between
//      neither. 0.96 s is L's;
//    * the close, `kFadeStartAfterClockSeconds` + `kFadeSeconds` after the failure tick: FadeStart is PROVEN to be the failure tick's world clock + 597.0 s (P6), 597 = WreckageDuration 600 s - FadeDuration 3 s
//      (docs/caravans-rules.md:65-67) is the reading that fits, and the wagon is closed when the fade is over -- INFERRED: no channel close is captured (L ends 2.24 s, A 6.04 s after FadeStart);
//    * the speed restore, `kCombatEndsAfterSeconds`: 5.04 s after the LAST hit that took Health, alive or dead -- INFERRED. The one capture that shows it (A pkt870: Caravan_MoveSpeed 210.847 and bInCombat false) is a
//      dead wagon, 5.04 s after its lethal hit, and the lethal hit is the last one there; that a hit on a wagon that stands moves the same timer is a reading by analogy with the server's own `player_in_combat` (a PvP blow within
//      InCombatTimer), not something a capture shows. A timer started by the death alone would leave a wagon that stands and is not hit again at its halved speed for good. A new hit while in combat moves the
//      timer and tells no second combat state; a hit after the combat left puts it in again, with the halved speed again. L's window ends 3.2 s after its death, so only A shows the restore; it is told only for a wagon
//      that was put in combat by a hit, and a lethal hit on a wagon that was not in combat starts none (L).
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "world/npc.h"
#include "world/relationships.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// A wagon's body in the combat world, as `NpcCombatWorld` takes it: `add(placement, actor)`, then `bind(actor, stats_guid, combat_guid, floating_text_guid, capsule_guid, server_id, randomizer, 0, ability_guid)`
/// (the channel is per VIEW for a wagon and the guids that read it are zero). Four of the guids are ZERO on purpose: see the header.
struct WagonBody {
    uint64_t actor = 0;                   // the key of the combat world: the wagon actor's ObjectId
    aoc::world::NpcPlacement placement;   // dummy, respawn 0, the wagon's MaxHealth as the health it is registered with, where it stands
    int32_t health = 0;                   // the Health the wagon has NOW (0 .. MaxHealth): `stand_in` sets the body to it, so that a body stood again after a wound is as hurt as the wagon is
    uint64_t stats_guid = 0, combat_guid = 0, floating_text_guid = 0, ability_guid = 0;   // zero: nothing is replicated by the NPC roads
    uint64_t capsule_guid = 0;            // the TrailerTargetCollision box, what a hit confirmation names
    uint32_t server_id = 0, randomizer = 0;   // the wagon's own, the rest of the box's network GUID
    double physical_mitigation_rating = 0.0;  // crafted wagon part PhysicalMitigationRating sum
    double magical_mitigation_rating = 0.0;   // crafted wagon part MagicalMitigationRating sum
};

/// Stands `body` in a combat world (`aoc::world::NpcCombatWorld`, which is the server's; a test's own world with the same four calls): `add(body.placement, body.actor)`, `bind(body.actor, body.stats_guid, body.combat_guid,
/// body.floating_text_guid, body.capsule_guid, body.server_id, body.randomizer, 0, body.ability_guid)` -- the four zero guids and no channel, which is per VIEW for a wagon -- and then the Health the wagon has now. `add` gives
/// the placement's (the MaxHealth) and is a no-op for an actor already registered, so the Health is set on whatever body stands. A template, so that this library never links the combat world: the relay of the server and the
/// tests each call it on their own, and the Health a body is stood with is written in this one place. A body that fell (`NpcCombatWorld::strike` killed it) is stood anew by `forget` first (ICaravanSink::body_gone).
template <class CombatWorld>
void stand_in(CombatWorld& world, const WagonBody& body) {
    world.add(body.placement, body.actor);
    world.bind(body.actor, body.stats_guid, body.combat_guid, body.floating_text_guid, body.capsule_guid, body.server_id, body.randomizer, 0, body.ability_guid);
    if (auto* const standing = world.mutable_find(body.actor)) {
        standing->health = body.health;
        if constexpr (requires { standing->base_physical_mitigation_rating; standing->base_magical_mitigation_rating; }) {
            standing->base_physical_mitigation_rating = body.physical_mitigation_rating;
            standing->base_magical_mitigation_rating = body.magical_mitigation_rating;
        }
    }
}

class ICaravanDamageSink {
public:
    virtual ~ICaravanDamageSink() = default;

    /// The wagon is hurt and stands (or has been healed): its Health is `health`. `enters_combat` is true for the hit that took some while the wagon was NOT in combat: it is in combat from then on (CombatInfo bInCombat true)
    /// and its Caravan_MoveSpeed is halved, in the same delta as the Health (CaravanDeathCodec::combat_state, then CaravanBoostCodec::public_change on health_item and move_speed_item; L pkt176). A later hit while it is in combat, and a heal: public_change on health_item alone.
    virtual void health_changed(const std::string& wagon, float health, bool enters_combat) = 0;
    /// The lethal hit: Health 0 on the chain and the death tick (CaravanDeathCodec::death_tick, then ~30 ms later second_actor_block). Once per wagon.
    virtual void killed(const std::string& wagon) = 0;
    /// `CaravanDamage::kCrateDelaySeconds` after the death: the failure tick. `clock_seconds` is the world clock of the packet it travels in (FadeStart is that + CaravanDeathCodec::kFadeStartAfterClockSeconds):
    /// the crates down, the event ended Failed, the wagon's quest row deleted, FadeStart. True when it was done. False when it could not be (an unknown commit, a refused one): nothing is kept of it, and the sink is
    /// asked again `CaravanDamage::kRetrySeconds` later while the wagon stays dead.
    virtual bool crates_down(const std::string& wagon, double clock_seconds) = 0;
    /// `CaravanDamage::kCombatEndsAfterSeconds` after the LAST hit that took Health (the wagon alive or dead), for a wagon that was put in combat: bInCombat false and Caravan_MoveSpeed restored
    /// (CaravanDeathCodec::combat_state(false), then public_change on move_speed_item; A pkt870). INFERRED for a wagon that stands.
    virtual void combat_ended(const std::string& wagon) = 0;
    /// The fade is over: the wagon goes (CaravanService's retirement). The component has forgotten it.
    virtual void closed(const std::string& wagon) = 0;
};

class CaravanDamage {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    /// Death tick to failure tick: SERVER CHOICE, L's 962.96 ms (A's was 431.64 ms). See the header.
    static constexpr double kCrateDelaySeconds = 0.96;
    /// The last hit that took Health to the speed restore: A pkt870, 5.04 s after the lethal hit (docs/caravans-kill.md section 3, kill_restore_a_pkt870). For a wagon that stands it is INFERRED; see the header.
    static constexpr double kCombatEndsAfterSeconds = 5.04;
    /// UCaravanVehicleComponent's FadeDuration, 3000 ms (docs/caravans-rules.md:66): FadeStart to the close. INFERRED as the wagon's lifetime past FadeStart; see the header.
    static constexpr double kFadeSeconds = 3.0;
    /// How long a refused failure tick waits for the next try: the cadence of the turn-in's re-read (CaravanTurnIn::kReadRetrySeconds).
    static constexpr double kRetrySeconds = 5.0;

    explicit CaravanDamage(ICaravanDamageSink& sink) : sink_(sink) {}

    /// The wagon's body for the combat world (see the header), at the Health the wagon's stats hold now. Throws std::invalid_argument for a wagon with no actor, a MaxHealth that is not a positive number an int32 holds, or a Health
    /// that is not a positive number (a wagon that stands has one: `stand` refuses the same).
    static WagonBody body(const aoc::protocol::emit::CaravanOpenParams& wagon,
                          double physical_mitigation_rating = 0.0,
                          double magical_mitigation_rating = 0.0);

    /// The wagon's side of the question "who may hit it": the alignments of its open (`CaravanOpenCodec::alignments`), each with the instances it carries (a record with none carries the all-zero instance, as a character's
    /// does), `instances` set so that the catalog compares them, no default relationship and no context. Throws what `alignments` throws (a loaded wagon with no quest).
    static aoc::world::RelationshipSide side(const aoc::protocol::emit::CaravanOpenParams& wagon);

    // ---- the state ------------------------------------------------------------------

    enum class Phase : uint8_t { Standing, Killed, CratesDown };
    struct State {
        Phase phase = Phase::Standing;
        float health = 0, max_health = 0;
        bool in_combat = false;       // put there by a hit that took Health, taken out `kCombatEndsAfterSeconds` after the LAST such hit (INFERRED, see the header): the wagon's speed is halved meanwhile
        TimePoint died_at{};          // Killed, CratesDown
        TimePoint close_at{};         // CratesDown: when the wagon goes
    };

    /// The wagon stands with the Health and MaxHealth of `stats` (its own, the open's). False, and nothing held, for an empty key, a Health or MaxHealth that is not a positive number, and a wagon that stands already.
    bool stand(const std::string& wagon, const aoc::protocol::emit::CaravanStats& stats);

    enum class HitOutcome : uint8_t {
        Unknown,     // no such wagon
        Dead,        // it is dead: a dead wagon takes no hit, nothing was told
        Unchanged,   // the Health is what it was (or is not a number): nothing was told
        Changed,     // the Health moved and the wagon stands: `health_changed`
        Killed,      // the Health is 0: `killed`
    };
    /// The combat world's body of `wagon` has `health` now (NpcCombatant::health after a strike): clamped to 0 .. MaxHealth, a value below zero is the death and never a negative Health. The sink is told after the
    /// state is set. Only a wagon that stands takes it.
    HitOutcome hit(const std::string& wagon, float health, TimePoint now);

    /// Brings every wagon to where `now` puts it: for a dead one the failure tick once the crate delay is over (and again after a refusal), for any in combat the speed restore, and for a dead one the close once the fade is
    /// over -- in that order, one wagon at a time, the crates never skipped. `world_seconds` is the world clock of this tick's packets (ICaravanSink::world_seconds), which FadeStart is made from.
    void step(TimePoint now, double world_seconds);

    /// The wagon goes some other way (cleared, torn down): it is forgotten and the sink is told nothing. False for a wagon not held.
    bool forget(const std::string& wagon);

    std::optional<State> of_wagon(const std::string& wagon) const;
    size_t count() const { return wagons_.size(); }

private:
    struct Wagon {
        std::string key;
        State state;
        TimePoint crates_at{};         // Killed: when the failure tick is asked for (again)
        TimePoint combat_ends_at{};    // any phase: the speed restore, while `state.in_combat`; moved by every hit that took Health
    };
    Wagon* find(const std::string& wagon);
    const Wagon* find(const std::string& wagon) const;
    static TimePoint after(TimePoint from, double seconds);
    /// What is due for `key` at `now`: the failure tick, the restore and the close, in that order. The wagon is looked up again after every call on the sink, which may have forgotten it.
    void advance(const std::string& key, TimePoint now, double world_seconds);

    ICaravanDamageSink& sink_;
    std::vector<Wagon> wagons_;
};

}  // namespace aoc::net
