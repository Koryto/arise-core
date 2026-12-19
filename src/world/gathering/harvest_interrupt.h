#pragma once
// When a harvest in progress ends without its reward (docs/gathering-wire.md
// "Interrupt: 175"): the rules, kept apart from the sends GameServer makes
// for them (game_server_gathering.inl, `interrupt_gathering`) so a test can
// hold them without a server.
//
// Retail's one interrupt on the wire answers a 945 sent while the character
// was still sliding; the client sends no cancel of its own for foliage, so
// the server decides. ABaseCharacter declares OnNewAbilityStarted,
// OnNewMovementStarted and OnTakeDamageBP beside its channelling; this
// server ends a harvest on a move, on a blow (a hunting catch only under
// crowd control, `harvest_ended_by_blow`), and on an ability whose
// montage fails retail's harvest predicate (`harvest_ended_by_ability`),
// on death, on a second interaction that replaces it, on the client's own
// ServerInterruptChannel, when the tool it began with is taken off or
// changed, and when the connection leaves the world. A 945 it refuses
// before any harvest starts is answered with the same 175
// (FoliageRequestReply, below).
#include "world/gathering/gathering.h"

#include <chrono>
#include <functional>
#include <map>
#include <utility>

namespace aoc::world {

/// A step this soon after the harvest started still belongs to the walk up
/// to the node: a move packet sent just before the 945 can arrive just
/// after it. The consumable's own CancelOnMove rule uses the same 300 ms
/// (consumables.inl, `Consumable_Food_CancelOnMoveOrDamage`). In the 21
/// finished harvests the 2026-10-01 protocol observations covers, foliage and actor
/// alike, the character never moved more than 1 cm; the one that never
/// finished moved 32 times, up to 47 cm a step.
inline constexpr std::chrono::milliseconds kHarvestMoveGrace{300};

/// Why a running harvest has ended on its own, checked every combat pass:
/// the character died, or moved (by more than the centimetre
/// `abilities::follow_move` counts) after the grace above. nullptr: it goes
/// on. `last_moved_at` is `ClientState::last_moved_at`, `began` when the
/// session was committed.
inline const char* harvest_broken(std::chrono::steady_clock::time_point began,
                                  std::chrono::steady_clock::time_point last_moved_at, bool dead) {
    if (dead) return "died";
    if (last_moved_at > began + kHarvestMoveGrace) return "moved";
    return nullptr;
}

/// Whether a blow that lands ends the harvest (`GameServer::interrupt_gathering_on_blow`). A hunting catch (a
/// carcass, `GatheringNode::carcass_actor`) goes on: players report that live they could tank hits while the catch
/// ran and only crowd control stopped it (#1622; INFERRED, no capture of a catch under blows has been read). Every
/// other harvest ends on the blow (OnTakeDamageBP), as before; whether gathering should too is a separate call
/// (#1601, #1615). A blow that kills ends a catch all the same: the dead catch nothing.
inline bool harvest_ended_by_blow(const GatheringNode& node) { return !node.carcass_actor; }

/// Whether crowd control ends the harvest, checked every combat pass (`interrupt_gathering_if_broken`).
/// `held`: a standing effect locks the character's abilities or movement (world/crowd_control.h `locks_abilities`,
/// `locks_movement`: a stun, a knockdown, a sleep, a root, a freeze). A hunting catch ends on it; the other
/// harvests already end on the blow that brought it (`harvest_ended_by_blow`), so their rule is unchanged. A
/// silence or a disarm is left out: their ability-disable filter (`AbilitiesToDisableId`) is not exported, and the
/// silence filter read so far blocks archetype and special abilities, not an interaction.
inline bool harvest_ended_by_crowd_control(const GatheringNode& node, bool held) { return node.carcass_actor && held; }

/// Why a running harvest ends when the worn equipment changes: the tool it
/// began with (`GatheringNode::tool_instance_id`, in `tool_slot`) is no
/// longer the one worn there -- taken off, or another put on in its place.
/// nullptr: the same tool is still worn, or the harvest named none. A harvest
/// whose tool went could otherwise finish, pay in full and never wear it
/// (docs/durability.md "Tools"). Whether retail ends it is not captured: this
/// is the rod's rule (sport_fishing_gear_changed, docs/sport-fishing.md R15)
/// applied to every tool.
inline const char* harvest_tool_changed(const GatheringNode& node,
                                        const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment) {
    if (node.tool_instance_id.empty()) return nullptr;
    const auto worn = equipment.find(node.tool_slot);
    if (worn == equipment.end()) return "the tool was taken off";
    if (worn->second.id != node.tool_instance_id) return "the tool was changed";
    return nullptr;
}

/// Whether an interrupt pays a harvest that is already `due` instead of ending
/// it unpaid (game_server_gathering.inl, `interrupt_gathering`). A blow, a
/// press or a step in the few hundred ms between `due` and the heartbeat's
/// finish must not take a finished harvest away -- but `tool_gone` (the
/// interrupt is the tool taken off or changed, `harvest_tool_changed`) ends it
/// unpaid even then: paying now would give the full reward with the tool
/// already gone, so it could not be worn (docs/durability.md "Tools").
/// `settle_due_harvest` pays a harvest that was due before the change, while
/// the tool is still worn; one that turns due between that check and the
/// change is this case.
inline bool interrupt_pays(bool due, bool tool_gone) { return due && !tool_gone; }

/// Whether an admitted ability ends a harvest. Retail's gathering channels
/// share one ActivePredicate with CancelChannelIfActivePredicateEverFails
/// (PlayerInteractionDef.json, first record at the Stone harvest). The
/// harvest ends when the ability plays a DefaultGroup montage and the player
/// is not using General_Sprint, or when it plays an EmoteGroup montage.
/// A song, a story or movement montage, a sprint, and an ability with no
/// montage do not. Hard crowd control is the predicate's other term; a blow
/// already ends the harvest, so it is not decided here (a hunting catch, which
/// a blow does not end, asks `harvest_ended_by_crowd_control`). `using_sprint` is
/// true when the ability just admitted is General_Sprint, or that sprint is
/// still held.
inline bool harvest_ended_by_ability(bool default_group, bool emote_group, bool using_sprint) {
    return (default_group && !using_sprint) || emote_group;
}

/// Whether two sessions harvest the same thing: the same carcass, the same
/// gatherable actor, or the same foliage instance (cell, component and
/// index, FName numbers included). A new interaction with the thing already
/// being harvested restarts it; one with anything else ends the old harvest
/// first.
inline bool same_harvest_subject(const GatheringNode& a, const GatheringNode& b) {
    if (a.carcass_actor || b.carcass_actor) return a.carcass_actor == b.carcass_actor;
    if (a.gatherable_actor || b.gatherable_actor) return a.gatherable_actor == b.gatherable_actor;
    return a.original_instance_index == b.original_instance_index && a.foliage_name == b.foliage_name &&
           a.foliage_name_number == b.foliage_name_number &&
           a.foliage_component_uuid == b.foliage_component_uuid &&
           a.foliage_component_number == b.foliage_component_number;
}

/// What `HarvestFinish` tells the host (`GameServer`, or a test's recording
/// sink) when a harvest reaches its finish time (`finish_gathering` /
/// `finish_hunting_harvest` in game_server_gathering.inl). Every path that
/// ends a harvest without a success reply sends the same end/failure that
/// `interrupt_gathering` sends and frees the harvester/target state the same
/// way, logging which finish-failure path fired (#235 family).
class IHarvestFinishSink {
public:
    virtual ~IHarvestFinishSink() = default;

    /// Whether `carcass_actor` is still live in `population_actors_`.
    virtual bool carcass_present(uint64_t carcass_actor) const = 0;

    /// Carcass harvest finished normally (`state` present and carcass actor
    /// still in `population_actors_`): grant reward, kill carcass, broadcast
    /// IC lock, send ChannelingData FINISH_SUCCESS.
    virtual void pay_hunting_carcass(const GatheringNode& node) = 0;

    /// Carcass harvest ended at finish without a reward (`!state` in
    /// `finish_gathering`, or `actor` missing from `population_actors_` in
    /// `finish_hunting_harvest`): send ChannelingData FINISH_FAIL and
    /// `drop_population_views(actor)`, the same release `interrupt_gathering`
    /// gives a carcass.
    virtual void fail_hunting_carcass(uint64_t carcass_actor, const char* why) = 0;

    /// Gatherable-actor harvest finished with `state` present: forwards to
    /// `GatherableActors::finish` (which itself calls `abandon` if the actor
    /// is no longer in `nodes_`).
    virtual void finish_gatherable_actor(const GatheringNode& node) = 0;

    /// Gatherable-actor harvest ended at finish without `state`: forwards to
    /// `GatherableActors::abandon`, sending ChannelingData FINISH_FAIL and
    /// releasing the node lock/view the same way `interrupt_gathering` does.
    virtual void fail_gatherable_actor(const GatheringNode& node, const char* why) = 0;

    /// Foliage harvest finished with `state` present: grant reward, deplete
    /// if granted, and send the FoliageData reset.
    virtual void pay_foliage(const GatheringNode& node) = 0;

    /// Foliage harvest ended at finish without `state`: send 175
    /// (`ClientInterruptInteractionWithFoliage`) and the FoliageData reset,
    /// the same way `interrupt_gathering` ends a foliage harvest.
    virtual void fail_foliage(const GatheringNode& node, const char* why) = 0;
};

class HarvestFinish {
public:
    explicit HarvestFinish(IHarvestFinishSink& sink) : sink_(sink) {}

    /// Drives the post-`cs.gathering.reset()` dispatch of `finish_gathering`:
    /// routes a carcass, gatherable actor or foliage node to its pay path when
    /// the character snapshot is present (and for a carcass, when its actor is
    /// still in `population_actors_`), or to the matching interrupt-style fail
    /// path when `has_character_state` is false or the carcass actor is gone
    /// (paths 2, 3 and 4 of test_harvest_interrupt's list of finish failures, plus foliage without a snapshot).
    void finish_node(const GatheringNode& node, bool has_character_state) {
        if (node.carcass_actor) {
            if (!has_character_state) {
                sink_.fail_hunting_carcass(node.carcass_actor, "finish_gathering: no character snapshot");
                return;
            }
            if (!sink_.carcass_present(node.carcass_actor)) {
                sink_.fail_hunting_carcass(
                    node.carcass_actor, "finish_hunting_harvest: carcass actor no longer in population_actors");
                return;
            }
            sink_.pay_hunting_carcass(node);
            return;
        }
        if (node.gatherable_actor) {
            if (!has_character_state) {
                sink_.fail_gatherable_actor(node, "finish_gathering: no character snapshot");
                return;
            }
            sink_.finish_gatherable_actor(node);
            return;
        }
        if (!has_character_state) {
            sink_.fail_foliage(node, "finish_gathering: no character snapshot");
            return;
        }
        sink_.pay_foliage(node);
    }

private:
    IHarvestFinishSink& sink_;
};

/// A 945 is a harvest the client has already begun: it set its own FoliageData and started the montage before
/// sending (client protocol-ref), and refuses every other foliage interaction ("Unable to interact with Item while
/// gathering!") until a 175 or a FoliageData reset reaches it (protocol-ref, protocol-ref). Moving, the montage's own
/// end and /unstuck do not clear it; only a relog did. Retail's server answers a 945 that fails
/// CanInteractWithFoliage, or arrives with gathering switched off, with the 175 (protocol-ref -> protocol-ref). It is
/// silent when it finds no character or no foliage actor or component. This server answers those too (no character
/// snapshot, UnknownNode): its own choice, not retail's, because its design data can lack a component the client has
/// and a silent refusal strands the client (docs/gathering-wire.md "Every 945 is answered").
///
/// This answers the request once: `answered()` when the FoliageData start (or a 175 of the caller's own) went out,
/// otherwise `refuse` on the way out of scope -- whatever return or throw got there first. A `refuse` that throws is
/// swallowed: there is nothing else to tell that client, and a destructor must not throw. Built with an empty
/// function, it does nothing (the off switch, AOC_GATHER_REFUSAL_175_OFF).
class FoliageRequestReply {
public:
    explicit FoliageRequestReply(std::function<void()> refuse) : refuse_(std::move(refuse)) {}
    FoliageRequestReply(const FoliageRequestReply&) = delete;
    FoliageRequestReply& operator=(const FoliageRequestReply&) = delete;
    ~FoliageRequestReply() {
        if (auto refuse = std::exchange(refuse_, nullptr)) {
            try {
                refuse();
            } catch (...) {
            }
        }
    }

    void answered() noexcept { refuse_ = nullptr; }

private:
    std::function<void()> refuse_;
};

}  // namespace aoc::world
