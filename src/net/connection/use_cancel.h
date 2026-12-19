#pragma once
// A use cancelled while it still plays: a dodge rolled out of a cast
// (docs/abilities.md, "Cancelling a cast"; GameServer::cancel_running_uses).
//
// Bug #5 (Discord #bugs, 2026-10-08): "If I cast Judgement and then roll,
// the cast completes in the background, the damage is dealt, and the skill
// goes on cooldown." Retail's client sends nothing but the roll's own
// `ServerTriggerAbility(General_Dodge)`; the server works out for itself that
// the roll ends the cast. `CanUseAbility` (protocol-ref) asks `CanCancel`
// (protocol-ref) of every running instance in the same montage slot, and
// `General_Dodge`'s record has `bForceAnimCancel`, so the cast is cancelled
// and the roll starts at once. The cast's hits are montage notifies its
// montage never reaches, and its price, its charge and its cooldown come
// with `AoCAnimNotify_DeferredAbilityConsumption` -- 3.0354 montage seconds
// into Judgment -- which it never reaches either.
//
// This server used to queue the roll behind the cast ("starts 879 ms late"),
// end the cast on the wire only, and then free the cast's own hits to land
// on their nominal clock (`release_stranded_awaiting_hits`): damage dealt,
// Mana spent, cooldown started. What follows is the part of the cancel that
// does not need the server: which hits a cancel takes back, and what a
// charge given back means for the replicated cooldown.
#include "abilities/ability_catalog.h"
#include "abilities/anim_cancel_window.h"
#include "abilities/animation_gate.h"
#include "abilities/charged_cooldown.h"
#include "abilities/timing_catalog.h"
#include "abilities/use_receipt.h"
#include "net/connection/client_state.h"
#include "net/connection/held_loop.h"
#include "world/lingering_zones.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace aoc::net {

/// Whether `definition` is the Summoner pet's own ability rather than the
/// caster's: the guardian's Taunt, Brace, Stomp, Guard and Sit and the rest
/// of `Summoner_Pet_*`, or anything tagged `PetCommand`. Their montages are
/// the pet's (`ABLT_SpiritGuardian_*`), their requirements read
/// `GetCreatureOwner(GetOwner())` -- the owner is the pet -- and retail
/// reaches them through the pet bar's `(AbilityId, PetCommandId)` pairs
/// (docs/summoner.md), so whatever their `bForceAnimCancel` cancels is on
/// the pet's ability component, not on the caster's. This server takes the
/// press on the caster's own component (dragged onto the action bar), and
/// its force cancel would end the Summoner's own cast; a roll would end the
/// pet's taunt. Neither does: a pet's record is kept out of a cancel on
/// either side until a capture shows otherwise.
inline bool pets_own(const aoc::abilities::AbilityDefinition& definition) {
    if (definition.name.rfind("Summoner_Pet_", 0) == 0) return true;
    return std::find(definition.tags.begin(), definition.tags.end(), "PetCommand") != definition.tags.end();
}

/// Whether a cancel that is not a press's own (Esc, taking the reins, a lock on the caster) reaches the use `receipt` keeps: its
/// montage still plays at `now` (`hold_live`: its own hold stands), its ability is in the catalog and not a
/// `bNeverCancelAbility`, not a pet's (`pets_own`), and `spared()` -- the uses the server keeps out of any cancel -- says no.
/// `before_consumption` adds what Esc and taking the reins ask and a lock on the caster does not: a use that has not been
/// consumed and is not a held one. `spared` is asked last, only for a use that passed the rest.
template <class Spared>
inline bool cancellable_use(const aoc::abilities::UseReceipt& receipt, const aoc::abilities::AbilityDefinition* definition,
                            aoc::abilities::UseReceipt::Clock::time_point now, bool hold_live, bool before_consumption,
                            Spared&& spared, bool allow_unreleased_held = false) {
    if (!receipt.playing(now, hold_live)) return false;
    if (before_consumption && ((receipt.held && !allow_unreleased_held) || receipt.consumed(now))) return false;
    if (!definition || definition->never_cancel || pets_own(*definition)) return false;
    return !spared();
}

/// Whether a press of `incoming` cancels a running use of `running`: the
/// part of retail's `CanCancel` this server reads. The new ability's own
/// `bForceAnimCancel` cancels any *other* ability -- a dodge does not cancel
/// a dodge -- unless that one is `bNeverCancelAbility`. A running ability
/// the catalog does not know is not cancelled, and neither side may be a
/// pet's (`pets_own`). `bMayNotBeUsedSimultaneously` on either side is
/// `CastInProgress` before `CanCancel` is ever asked (`CanUseAbility`,
/// protocol-ref-protocol-ref): nothing is cancelled. A running use whose
/// AnimCancel window is open and admits the press is cancelled too
/// (`anim_cancel_window.h`, WeaponComboCancel), unless it is
/// `bNeverCancelAbility`, either side is a pet's or the press has no
/// montage (`cancelled_by`). The `CancelFrom` lists and the QuickCancel
/// fields are not read yet (docs/open-defects.md).
inline bool bard_mesmerizing_dance(const aoc::abilities::AbilityDefinition& ability) {
    return ability.id == 0x5429e5cb4e9009a2ULL || ability.name == "Bard_Dance_Mesmerizing";
}

inline bool general_dodge(const aoc::abilities::AbilityDefinition& ability) {
    return ability.id == 0x618d1b8c5678ULL || ability.name == "General_Dodge";
}

/// Whether `incoming` and `running` play in the same montage slot group
/// (`CanUseAbility` protocol-ref, `UAnimMontage::GetGroupName`
/// protocol-ref). Retail skips `CanCancel` whenever the two montages belong to
/// different groups (`EmoteGroup` vs `DefaultGroup`, `SongGroup` vs
/// `DefaultGroup`). Empty group on either side (design file not adopted or
/// montage-less press) falls back to same-group.
inline bool same_montage_group(const aoc::abilities::AbilityDefinition& incoming,
                               const aoc::abilities::AbilityDefinition& running) {
    if (incoming.montage_group.empty() || running.montage_group.empty()) return true;
    return incoming.montage_group == running.montage_group;
}

inline bool cancels(const aoc::abilities::AbilityDefinition& incoming,
                    const aoc::abilities::AbilityDefinition* running) {
    if (!incoming.force_anim_cancel || !running) return false;
    if (running->id == incoming.id) return false;
    if (pets_own(incoming) || pets_own(*running)) return false;
    if (incoming.may_not_be_simultaneous || running->may_not_be_simultaneous) return false;
    if (!same_montage_group(incoming, *running)) return false;
    // #1628: Mesmerizing Dance is not interrupted by another same-group ability (not even
    // Gambit or Clever Retort) -- only General_Dodge (or Esc via ServerEndAbility) may cancel it.
    if (bard_mesmerizing_dance(*running) && !general_dodge(incoming)) return false;
    return !running->never_cancel;
}

/// What `take_back_use` took back.
struct TakenBack {
    size_t hits = 0;        // landings its montage never reached
    size_t in_flight = 0;   // projectiles already loosed, left to land
    size_t sweeps = 0;      // area ticks never swept
    bool zone = false;      // the field its cast would have left on completion
    size_t total() const { return hits + sweeps + (zone ? 1 : 0); }
};

/// Everything use `instance` of `ability` was still to do at `now`, taken
/// out of the connection's queues.
///
/// A hit of that use is taken back while it is not yet due -- or still
/// waits on a branch its montage never reached -- unless it is already out
/// in the world: a projectile whose launch notify has passed
/// (`launched(hit)`, which the caller answers from the use's own timing)
/// lands where it was going, and so does a recursive landing, which only a
/// landed hit can have spawned. A hit already due lands: its notify was
/// reached. Another use's hits, of this ability or any other, are left
/// alone. An area tick of this ability not yet due is dropped (the queue
/// keeps no instance; one use of an ability plays at a time), and so is
/// the field a cast of this ability was to leave on completion.
inline TakenBack take_back_use(ClientState& cs, uint64_t ability, int32_t instance,
                               std::chrono::steady_clock::time_point now,
                               const std::function<bool(const ClientState::PendingHit&)>& launched) {
    TakenBack taken;
    auto& hits = cs.pending_hits;
    hits.erase(std::remove_if(hits.begin(), hits.end(),
                              [&](const ClientState::PendingHit& hit) {
                                  if (hit.ability_id != ability || hit.instance != instance) return false;
                                  if (hit.depth > 0) return false;
                                  if (!hit.awaits_branch && hit.due <= now) return false;
                                  // A later pass of a looped volley is stamped with the montage
                                  // release of its own loop (`released`): while that is still
                                  // ahead, the shot was never loosed, whatever `launched` reads.
                                  if (unreached(hit, now)) {
                                      ++taken.hits;
                                      return true;
                                  }
                                  if (hit.projectile && !hit.awaits_branch && launched && launched(hit)) {
                                      ++taken.in_flight;
                                      return false;
                                  }
                                  ++taken.hits;
                                  return true;
                              }),
               hits.end());
    auto& sweeps = cs.pending_sweeps;
    const auto before = sweeps.size();
    sweeps.erase(std::remove_if(sweeps.begin(), sweeps.end(),
                                [&](const ClientState::PendingSweep& tick) {
                                    return tick.ability_id == ability && tick.due > now;
                                }),
                 sweeps.end());
    taken.sweeps = before - sweeps.size();
    if (cs.pending_zone && cs.pending_zone.ability == ability) {
        cs.pending_zone = {};
        taken.zone = true;
    }
    // A Vessel's drain not yet due goes with its cast, as its hit would.
    if (cs.pending_vessel && cs.pending_vessel->ability == ability && cs.pending_vessel->instance == instance
        && (cs.pending_vessel->awaits_branch || cs.pending_vessel->due > now)) {
        cs.pending_vessel.reset();
        ++taken.hits;
    }
    return taken;
}

/// Where a press of `step` at play rate `rate` reaches the notify that leaves
/// its zones, in wall seconds into its montage (`UseReceipt::Zone::notify`,
/// `GameServer::leave_lingering_zones`): its first arrival with no flight --
/// the hit a zone stands at, or the fire key of the projectile that carries
/// one, whose field stands later, where the projectile lands. The moment a
/// cancel's `launched` reads for that projectile (`AbilityTiming::at_wall` of
/// the fire key, which `arrivals` uses for every notify), so a cancel never
/// takes back a field whose projectile it leaves flying, nor leaves one whose
/// projectile it takes back. Zero for a step with no notify.
inline double zone_notify(const aoc::abilities::AbilityTiming& step, double rate) {
    const auto erupts = step.arrivals(0.0, rate);
    return erupts.empty() ? 0.0 : static_cast<double>(erupts.front().at);
}

/// The zones use `receipt` stood up (`UseReceipt::zones`), at its cancel at
/// `now`: those whose notify its cancelled montage never reached are taken
/// back with its hits. One past its notify cannot be -- it is in the world,
/// or on its way there in a loosed projectile, which a cancel does not call
/// back (`take_back_use`) -- and the press stands with it
/// (`UseReceipt::placed_zone`, `settle_cancel`). How many it took back.
///
/// #86, client round 2026-10-19: `Tank_IntimidatingAura` queues its 8 s aura
/// at the press, to stand 0.39 s in. Its press was marked as having placed
/// the aura in the world at once, so a roll 0.11 s in took back the aura's
/// hit and left the aura to stand, and its price and cooldown with it, while
/// the client, which had cancelled the cast, showed the cooldown sweep gone.
inline size_t take_back_zones(aoc::world::LingeringZones& zones, aoc::abilities::UseReceipt& receipt,
                              std::chrono::steady_clock::time_point now) {
    std::vector<uint64_t> unreached;
    for (const auto& zone : receipt.zones)
        if (now < zone.notify) unreached.push_back(zone.instance);
    const auto taken = zones.take_back(unreached, now);
    receipt.placed_zone = taken < receipt.zones.size();
    return taken;
}

/// The montage-window fields of `receipt` (`UseReceipt::Zone::montage`)
/// ended with its montage: cancelled, interrupted, or its caster dead.
/// Retail ends that actor at the notify state's NotifyEnd, which an
/// interrupted montage fires too, so none outlives the use; its other
/// zones (a press's own field, one a loosed projectile carries) are not
/// touched, nor is any other use's. How many ended.
inline size_t retire_montage_fields(aoc::world::LingeringZones& zones, const aoc::abilities::UseReceipt& receipt,
                                    std::chrono::steady_clock::time_point now) {
    std::vector<uint64_t> fields;
    for (const auto& zone : receipt.zones)
        if (zone.montage) fields.push_back(zone.instance);
    return fields.empty() ? 0 : zones.retire(fields, now);
}

/// What giving a cancelled use's charges back means for the cooldown the
/// client is shown.
enum class ChargeBack {
    None,        // nothing was taken
    Quiet,       // the spend was never sent: put back, nothing to send
    QuietErase,  // put back, the pool is full and no window ever ran: drop the entry, send nothing
    Resend,      // the spend was sent: send the entry again with the charge back
    Removed,     // the spend was sent and the pool is full again: remove the entry, as a refill would
};

/// `charges` given back to `owed`. A spend whose cooldown has not started
/// yet (`due_at` still set, waiting for the cast's end) was never told to
/// the client, so putting it back needs no word; one that has started was,
/// and the client has to be told again -- removed, as `refill_cooldown`
/// removes an entry whose pool is full, or resent with the charge back.
inline ChargeBack give_charge_back(aoc::abilities::ChargedCooldown& owed, int32_t charges) {
    if (charges <= 0) return ChargeBack::None;
    const bool pending = owed.due_at > 0.0;
    owed.remaining = std::min(owed.maximum, owed.remaining + charges);
    owed.spent = std::max(0, owed.spent - charges);
    owed.due_at = 0.0;
    if (owed.remaining >= owed.maximum)
        return pending && owed.window_start == 0.0 ? ChargeBack::QuietErase : ChargeBack::Removed;
    return pending ? ChargeBack::Quiet : ChargeBack::Resend;
}

/// Whether `ability`'s hold still stands at `now` (abilities/animation_gate.h).
inline bool hold_live(const ClientState& cs, uint64_t ability, std::chrono::steady_clock::time_point now) {
    return aoc::abilities::held_by(cs.holding, ability) && now < cs.holding.until;
}

/// The receipts of the uses a press of `incoming` cancels at `now`: every
/// use still playing (`UseReceipt::playing`) that `cancels` says it ends,
/// oldest first. `find` resolves a receipt's ability; `spared` names the
/// uses the server keeps out of it whatever the record says -- a drain, a
/// rest, a fishing session. Nothing at all while any use still playing is
/// `bMayNotBeUsedSimultaneously` (or the press is): retail answers
/// `CastInProgress` for the whole press there, before its `CanCancel` walk.
///
/// `press_plays_montage` is whether the press has a montage at all; the
/// server asks its timing catalog, which holds every ability with an
/// animation. Retail's `CanUseAbility` walks `CanCancel` only for a press
/// whose montage is not null (protocol notes,
/// 920-925), so a press without one cuts nothing through a window: the
/// client never left the swing and would play it on, its hits taken back
/// here. What that press's own `bForceAnimCancel` cancels is as it was.
template <class Find, class Spared>
std::vector<aoc::abilities::UseReceipt> cancelled_by(const ClientState& cs,
                                                      const aoc::abilities::AbilityDefinition& incoming,
                                                      std::chrono::steady_clock::time_point now, Find&& find,
                                                      Spared&& spared, bool press_plays_montage = true) {
    std::vector<aoc::abilities::UseReceipt> out;
    if (incoming.may_not_be_simultaneous) return out;
    for (const auto& receipt : cs.use_receipts) {
        if (!receipt.playing(now, hold_live(cs, receipt.ability, now))) continue;
        const auto* running = find(receipt.ability);
        if (running && running->may_not_be_simultaneous) return {};
        if (spared(receipt.ability)) continue;
        if (incoming.force_anim_cancel && cancels(incoming, running)) {
            out.push_back(receipt);
            continue;
        }
        // An open window that admits the press ends the use. A press with no
        // window and no bForceAnimCancel still queues, as before. What keeps
        // a use out of a force cancel keeps it out of this one: a
        // bNeverCancelAbility, and a pet's record on either side (`pets_own`).
        // So does a press with no montage (`press_plays_montage`).
        if (!press_plays_montage || !running || running->never_cancel) continue;
        if (pets_own(incoming) || pets_own(*running)) continue;
        if (!same_montage_group(incoming, *running)) continue;
        const auto window = running->anim_cancel_at(receipt.animation);
        if (window && receipt.anim_cancel_open(now)
            && aoc::abilities::window_admits(*window, incoming.id == running->id, incoming))
            out.push_back(receipt);
    }
    return out;
}

/// Whether `incoming` has a running use whose ending AnimCancel window has not opened yet
/// (`now < *receipt.anim_cancel_from`) and will admit `incoming` once it does, while the use's
/// animation end is past `kMaxAnimationWait` (e.g. 0.0-0.49 s into a 4 s Bard dance): parking
/// `incoming` until the window opens prevents `admit`'s 3 s wait cap from starting `incoming`
/// immediately beside an uncancelled dance (#1628).
template <class Find, class Spared>
inline bool awaits_anim_cancel(const ClientState& cs, const aoc::abilities::AbilityDefinition& incoming,
                               std::chrono::steady_clock::time_point now, Find&& find, Spared&& spared,
                               bool press_plays_montage = true) {
    if (!press_plays_montage || incoming.may_not_be_simultaneous || pets_own(incoming)) return false;
    for (const auto& receipt : cs.use_receipts) {
        if (!receipt.playing(now, hold_live(cs, receipt.ability, now))) continue;
        if (!receipt.anim_cancel_ends || !receipt.anim_cancel_from || now >= *receipt.anim_cancel_from) continue;
        if (receipt.free_at - now <= aoc::abilities::kMaxAnimationWait) continue;
        const auto* running = find(receipt.ability);
        if (!running || running->never_cancel || running->may_not_be_simultaneous || pets_own(*running)) continue;
        if (!same_montage_group(incoming, *running)) continue;
        if (spared(receipt.ability)) continue;
        const auto window = running->anim_cancel_at(receipt.animation);
        if (window && aoc::abilities::window_admits(*window, incoming.id == running->id, incoming)) return true;
    }
    return false;
}

/// The use on record, while it is owed its end and its walk-out AnimCancel window
/// stands open at `now`, or null (`UseReceipt::anim_cancel_open`). Ending windows
/// (`anim_cancel_ends == true`, including `Bard_DanceCancel` since #1628) are
/// handled by `cancelled_by` instead. Cross-group abilities (`EmoteGroup` /
/// `SongGroup` vs `DefaultGroup`) run concurrently without touching the
/// foreground slot.
inline aoc::abilities::UseReceipt* open_to_anim_cancel(
    ClientState& cs, std::chrono::steady_clock::time_point now,
    const aoc::abilities::AbilityDefinition* /*incoming*/ = nullptr) {
    if (!cs.last_trigger_live) return nullptr;
    auto* receipt = aoc::abilities::receipt_of(cs.use_receipts, cs.last_trigger_ability, cs.last_trigger_instance);
    if (!receipt) return nullptr;
    // A window that ends the use is `cancelled_by`, not a walk-out. Claiming
    // it here would cut a combo swing the record ignores (the next swing).
    if (receipt->anim_cancel_open(now) && !receipt->anim_cancel_ends) return receipt;
    return nullptr;
}

/// Whether a parked press of `parked` may wake at `now` because the running use's
/// AnimCancel window has opened: either a walk-out (`open_to_anim_cancel`) or an
/// ending window (`cancelled_by`, such as `Bard_DanceCancel` at 0.5 s, #1628).
template <class Find, class Spared>
inline bool anim_cancel_wakes_parked(ClientState& cs, const aoc::abilities::AbilityDefinition* parked,
                                     std::chrono::steady_clock::time_point now, Find&& find, Spared&& spared,
                                     bool press_plays_montage = true) {
    if (open_to_anim_cancel(cs, now, parked)) return true;
    return parked
        && !cancelled_by(cs, *parked, now, std::forward<Find>(find), std::forward<Spared>(spared),
                         press_plays_montage)
                .empty();
}

/// The character walks out of `receipt` through its open window: free now, so
/// the press that did it starts now, and the use no longer plays, so nothing
/// later cancels it. It is not cancelled: the hits it has queued and the field
/// it stands run on their own clocks, which is what the report asks of a dance
/// and what retail shows it (the player's word, no capture yet), and it keeps
/// its price and its cooldown. A roll, whose `bForceAnimCancel` does cancel,
/// still ends them (`cancel_running_uses`).
inline void walk_out_of_use(ClientState& cs, aoc::abilities::UseReceipt& receipt,
                            std::chrono::steady_clock::time_point now) {
    receipt.free_at = now;
    cs.ability_start = now;
    cs.animation_free_at = now;
}

/// Wall seconds from a cast's start until its cooldown window should open
/// (`GameServer::replicate_cooldown`): zero when the played step has no cast bar
/// (`cast_end <= 0`), otherwise the step's `AoCAnimNotify_DeferredAbilityConsumption`
/// notify (`consume_at`) on the branched wall clock (`AbilityTiming::at_wall`),
/// falling back to `cast_end` when the montage carries no consumption notify (#1705).
inline double cooldown_delay_seconds(const aoc::abilities::AbilityTiming& played,
                                     std::optional<float> consume_at,
                                     double rate,
                                     double resume) {
    if (!(played.cast_end > 0)) return 0.0;
    if (consume_at) return played.at_wall(*consume_at, rate, resume);
    return played.at_wall(played.cast_end, rate, 0.0);
}

/// Whether `ability_id`'s pending cooldown (`due_at > 0`) is still held back by a
/// live held-cast receipt whose consumption notify lies past its hold loop
/// (`consumed_after_release` and not yet `struck`, #1705). `key_of(ability)` maps
/// a receipt's ability to its cooldown holder (`GameServer::cooldown_key`).
template <class CooldownKey>
inline bool cooldown_waits_on_hold(const ClientState& cs, uint64_t ability_id,
                                   aoc::abilities::UseReceipt::Clock::time_point now,
                                   CooldownKey&& key_of) {
    return std::any_of(cs.use_receipts.begin(), cs.use_receipts.end(),
        [&](const aoc::abilities::UseReceipt& receipt) {
            return receipt.consumed_after_release && !receipt.struck
                && hold_live(cs, receipt.ability, now)
                && key_of(receipt.ability) == ability_id;
        });
}

/// Whether an unconsumed, single-target cast whose pending landing(s) were just
/// dropped because its target died or vanished (`drain_pending_hits`) should be
/// cancelled and refunded before it reaches `consumes_at` (#1705).
///
/// Only applies when the ability requires a valid target (`requires_valid_target`),
/// its receipt still plays with a `consumes_at` notify not yet reached at `now`,
/// the ability is cancellable (known, not `never_cancel`, not `pets_own`, not
/// spared), and no other live target landing, pending sweep, or cast-end zone
/// remains for this use. Pure caster-self extras (`on_self && !helped && target
/// == caster_actor`) do not keep a dead-target cast alive.
template <class Spared>
inline bool orphaned_cast_cancels(const ClientState& cs,
                                  const aoc::abilities::UseReceipt& receipt,
                                  const aoc::abilities::AbilityDefinition* definition,
                                  bool requires_valid_target,
                                  uint64_t caster_actor,
                                  aoc::abilities::UseReceipt::Clock::time_point now,
                                  bool hold_live_now,
                                  Spared&& spared) {
    if (!requires_valid_target || !receipt.consumes_at) return false;
    if (!receipt.playing(now, hold_live_now) || receipt.consumed(now, hold_live_now)) return false;
    if (!definition || definition->never_cancel || pets_own(*definition)) return false;
    if (spared()) return false;
    const bool has_live_target_hit = std::any_of(cs.pending_hits.begin(), cs.pending_hits.end(),
        [&](const ClientState::PendingHit& hit) {
            if (hit.ability_id != receipt.ability || hit.instance != receipt.instance || hit.depth != 0)
                return false;
            if (hit.on_self && !hit.helped && hit.target == caster_actor)
                return false;
            return true;
        });
    if (has_live_target_hit) return false;
    if (cs.pending_zone && cs.pending_zone.ability == receipt.ability) return false;
    const bool has_sweep = std::any_of(cs.pending_sweeps.begin(), cs.pending_sweeps.end(),
        [&](const ClientState::PendingSweep& tick) { return tick.ability_id == receipt.ability; });
    return !has_sweep;
}

/// The receipt of use `instance`, taken off the list: it has been
/// cancelled, and nothing is left to give back twice.
inline void forget_receipt(ClientState& cs, int32_t instance) {
    auto& receipts = cs.use_receipts;
    receipts.erase(std::remove_if(receipts.begin(), receipts.end(),
                                  [&](const aoc::abilities::UseReceipt& kept) { return kept.instance == instance; }),
                   receipts.end());
}

}  // namespace aoc::net
