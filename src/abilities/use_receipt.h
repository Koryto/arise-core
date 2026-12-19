#pragma once
// What a use took when it was admitted, kept while its montage still plays,
// so that a cancel can give back what the use had not yet earned
// (net/connection/use_cancel.h; docs/abilities.md, "Cancelling a cast").
//
// Retail pays for a cast where its montage carries
// `AoCAnimNotify_DeferredAbilityConsumption` -- `Cleric_Judgment` at 3.0354
// montage seconds, past its cast bar -- and a cast rolled out of before that
// never pays at all: no Mana, no Divine Power, no charge, no cooldown
// (`HandleDeferredAbilityConsumptionNotify`, protocol-ref). This server takes
// the price and the charge at the press, as it always has, and keeps this
// receipt so that a cancel before the consumption point can hand them back.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "features/combat/data/admitted_use_choice.h"

namespace aoc::abilities {

/// One stat a use paid (`GameServer::pay_for_use`).
struct PaidPrice {
    uint64_t stat_id = 0;
    // The pool's name, or the effect stat's own name as `move_effect_stat`
    // moved it (`Cleric_DivinePower`).
    std::string stat;
    float amount = 0;
    // Health, Mana or Stamina (`world::pool_of`); otherwise an effect stat
    // moved by name between the bounds the engine gives it.
    bool pool = false;
};

struct UseReceipt {
    using Clock = std::chrono::steady_clock;
    uint64_t ability = 0;
    int32_t instance = 0;     // the client's own ClientInstanceId
    int32_t animation = 0;    // the step the client played
    Clock::time_point started{};   // where its montage begins (`begin_animation`)
    Clock::time_point free_at{};   // where it lets the character go (`animation_free_at`)
    // The speed stat its montage was given at the press
    // (`GameServer::cast_speed_stat`). A cancel places its projectiles'
    // launches on this clock, the press's, as its consumption and its zones'
    // notifies were placed, whatever the stat does after: a press queued
    // behind it takes `use_speed` over.
    double speed = 1.0;
    // When its montage reaches the consumption notify, on the wall clock.
    // Nothing for a use whose montages carry none: it is consumed at its
    // trigger.
    std::optional<Clock::time_point> consumes_at;
    // The same notify in montage seconds, the clock a landing carries
    // (`PendingHit::montage`); negative when there is none.
    float consume_montage = -1.0f;
    // Its montage's AnimCancel window on the wall clock
    // (`AbilityDefinition::anim_cancel_at`), through the same clock as
    // `consumes_at`. Nothing for a use the server reads no window for.
    std::optional<Clock::time_point> anim_cancel_from;
    std::optional<Clock::time_point> anim_cancel_until;
    // The window ends the use (WeaponComboCancel, Bard_DanceCancel) rather than
    // walking out of it. `open_to_anim_cancel` must not claim it: a press the
    // record ignores (the next weapon swing) would otherwise cut the combo.
    bool anim_cancel_ends = false;
    // A held cast whose notify lies past the section its hold loops in
    // (`Cleric_Deliverance`, `Mage_LightningStrike`): its montage does not
    // reach the notify while the key is down, however long that is.
    bool consumed_after_release = false;
    // Its montage was moved off its nominal clock -- the client's branch or
    // the hold's release jumped it to its last section -- and `consumes_at`
    // was placed again from there (`moved_on`). Once only: a later branch
    // report of the same use is not its cast completing again.
    bool moved = false;
    // One of its own landings at or past the consumption notify has come
    // due (`note_landing`): its montage reached the notify, whatever the
    // clock above says.
    bool struck = false;
    bool held = false;
    std::vector<PaidPrice> paid;
    int32_t charges = 0;      // how many charges the use took from its pool
    // Fortify pays at its DeferredAbilityConsumption notify, after its
    // effect has read current Courage. Until then there is nothing to refund.
    bool deferred_cost = false;
    // Cast-time uses with AoCAnimNotify_DeferredAbilityConsumption defer
    // `effects().ability_consumed` and `consume_breaks_effects` until their
    // consumption notify (`#1759`), so passive Consume reactions (such as
    // Mage_EE_Apply / Mage_Amplification_Apply) never mark `reacted` on press
    // and block Mana/cooldown refund when the cast is interrupted before launch.
    bool deferred_consume = false;
    // The effects its press put on the caster that were not standing
    // before it (`GameServer::apply_ability_effects`): a cancel before the
    // use is consumed takes them off, as retail's cancelled montage never
    // reached the notify that puts them on.
    std::vector<uint64_t> put_on;
    // A lingering zone its press stood up (`world::LingeringZones::place`'s
    // instance), and when its montage reaches the notify that leaves it: the
    // hit the zone stands at, or the fire key of the projectile whose landing
    // spawns it, which stands later, where the projectile lands
    // (`Tank_AbsorptionField`'s banner). A cancel before then takes the zone
    // back with the hits (`aoc::net::take_back_zones`): the cancelled montage
    // never reaches that notify. After it the zone comes all the same, as a
    // loosed projectile lands (`take_back_use`).
    struct Zone {
        uint64_t instance = 0;
        Clock::time_point notify{};
        // Stood by a montage window (`stand_montage_fields`): retail keeps
        // that actor per notify state (UAoCAnimNotifyState_LingeringZone,
        // FRuntimeInfoFromLingeringEffectStateWrapper) and its NotifyEnd --
        // which an interrupted or blended-out montage fires too -- ends it.
        // So it ends with the use (`aoc::net::retire_montage_fields`).
        bool montage = false;
    };
    std::vector<Zone> zones;
    // Its press renewed an effect already standing on the caster, or a
    // passive's reaction to it moved something (`ability_consumed`), or a
    // zone it stood up was past its notify when it was cancelled
    // (`placed_zone`, which `aoc::net::take_back_zones` sets): what that
    // changed cannot be taken back, so a cancel leaves the press standing --
    // its price, its charge, what it put on (`settle_cancel`).
    bool renewed = false;
    bool reacted = false;
    bool placed_zone = false;
    // Frozen admission data, moved from the accepted press before this
    // receipt was built. The receipt's existing lifetime owns it.
    std::optional<AdmittedUseChoice> admitted_choice;
    // A server-selected montage branch keeps its full-length cleanup
    // separate from free_at, its earlier recovery gate (docs/tank-fixes.md).
    std::optional<Clock::time_point> cleanup_at;
    // How far `moved_with_cast` has moved `started`, in all: `started -
    // moved_by` is still the press, which a step's grace counts from
    // (`aoc::combat::cast_cancelled_by_movement`).
    Clock::duration moved_by{};

    /// Whether the use has paid for itself by `now`. `hold_live` says
    /// whether this use's own hold still stands.
    bool consumed(Clock::time_point now, bool hold_live = false) const {
        if (!consumes_at || struck) return true;
        if (consumed_after_release && hold_live) return false;
        return now >= *consumes_at;
    }
    /// Whether its montage still holds the character at `now`: before its
    /// gate, or for as long as its own hold stands.
    bool playing(Clock::time_point now, bool hold_live = false) const {
        return now < free_at || (held && hold_live);
    }
    /// Whether any press may leave it at `now`: it still holds the character
    /// and its AnimCancel window is open.
    bool anim_cancel_open(Clock::time_point now) const {
        return playing(now) && anim_cancel_from && now >= *anim_cancel_from && now < *anim_cancel_until;
    }
    /// Keep branch cleanup/duplicate-release identity after recovery, without
    /// making that already recovered use eligible for animation cancellation.
    /// end_ability clears cleanup_at after using its deadline; pruning before
    /// that end must not discard the deadline on the update it becomes due.
    bool retained(Clock::time_point now, bool hold_live = false) const {
        return playing(now, hold_live) || cleanup_at.has_value();
    }
    /// Its montage has been moved on -- a release or a branch -- and now
    /// reaches the consumption notify at `at`, whatever the key does.
    void moved_on(Clock::time_point at) {
        consumes_at = at;
        consumed_after_release = false;
        moved = true;
    }
    /// Its cast's schedule moved `by` on the wall clock at `now` -- a
    /// progress modifier completing or moving the cast (Divine Infusion,
    /// Accelerative; `GameServer::move_running_cast`): where its montage
    /// began and where it lets the character go move with it, as
    /// `ability_start` and `animation_free_at` do, and its consumption does
    /// when the notify lies at or past the cast's end `cast_end` (montage
    /// seconds), as the landings there do (`aoc::net::shift_cast_hits`). None
    /// of it into the past; a consumption already reached, one its strike
    /// has reached (`struck`) or one inside the cast stays where it was. A
    /// montage that branches has its consumption placed again from the resume
    /// by the jump that follows (`moved_on`). `moved_by` keeps the press where
    /// it was: a step before the cast began, or inside its grace, is still no
    /// step out of it (`aoc::combat::cast_cancelled_by_movement`).
    void moved_with_cast(Clock::duration by, float cast_end, Clock::time_point now) {
        started += by;
        moved_by += by;
        free_at = std::max(free_at + by, now);
        if (consumes_at && !struck && consume_montage >= cast_end && *consumes_at > now)
            consumes_at = std::max(*consumes_at + by, now);
    }
};

/// The receipt of use `instance` of `ability`, or null. An instance of 0
/// is read as the newest receipt of that ability, the way
/// `aoc::net::hit_is_last_trigger_use` reads `last_trigger_instance` once
/// `take_use_end` has cleared it.
inline UseReceipt* receipt_of(std::vector<UseReceipt>& receipts, uint64_t ability, int32_t instance) {
    for (auto it = receipts.rbegin(); it != receipts.rend(); ++it)
        if (it->ability == ability && (instance == 0 || it->instance == instance)) return &*it;
    return nullptr;
}

/// A landing of use `instance` of `ability` has come due at montage time
/// `montage`. At or past the use's consumption notify, the montage has
/// reached it: the use is consumed from now on, whatever its clock said --
/// a branch the client reported early, a release that moved the strike.
/// A recursive landing (`depth` above 0) says nothing about the montage.
inline void note_landing(std::vector<UseReceipt>& receipts, uint64_t ability, int32_t instance, float montage,
                         int depth = 0) {
    if (depth > 0) return;
    for (auto& receipt : receipts)
        if (receipt.ability == ability && receipt.instance == instance && receipt.consumes_at
            && receipt.consume_montage >= 0 && montage >= receipt.consume_montage)
            receipt.struck = true;
}

/// What a cancel settles for one cancelled use (`GameServer::cancel_running_uses`).
struct CancelSettlement {
    bool consumed = false;        // its montage had reached the consumption notify
    bool refund = false;          // its price and charges are given back
    bool take_off = false;        // what its press put on comes off
    bool start_cooldown = false;  // a cooldown it still owed for its cast's end starts now
};

/// The settlement of a use cancelled at `now`. Consumed: everything
/// stands, and the cooldown its cast end was to start starts now -- the
/// cast is over. Not consumed: what its press put on comes off, and its
/// price and charges come back -- unless the press did something that
/// cannot be taken back (`renewed`, `reacted`, `placed_zone`). Then the press stands as a
/// whole, as a consumed one does -- its price, its cooldown, what it put
/// on -- rather than half of it: only its hits not yet due are taken back.
inline CancelSettlement settle_cancel(const UseReceipt& receipt, UseReceipt::Clock::time_point now,
                                      bool hold_live) {
    CancelSettlement settled;
    settled.consumed = receipt.consumed(now, hold_live);
    if (settled.consumed || receipt.renewed || receipt.reacted || receipt.placed_zone) {
        settled.start_cooldown = true;
        return settled;
    }
    settled.take_off = true;
    settled.refund = true;
    return settled;
}

/// The receipts kept: the new one, and of the others only those whose use
/// still plays or owes its separate branch cleanup. Recovery alone no longer
/// needs cancellation data, but branch cleanup/repeated release still needs
/// the exact use identity. `hold_live(ability)` says
/// whether that ability's hold still stands. A receipt for the new one's
/// own instance is replaced, not doubled.
template <class HoldLive>
void keep_receipt(std::vector<UseReceipt>& receipts, UseReceipt receipt, UseReceipt::Clock::time_point now,
                  HoldLive&& hold_live) {
    receipts.erase(std::remove_if(receipts.begin(), receipts.end(),
                                  [&](const UseReceipt& kept) {
                                      return kept.instance == receipt.instance
                                          || !kept.retained(now, hold_live(kept.ability));
                                  }),
                   receipts.end());
    receipts.push_back(std::move(receipt));
}

}  // namespace aoc::abilities
