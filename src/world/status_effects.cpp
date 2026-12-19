// Holds the bodies of EffectHolder's longer members, moved out of status_effects.h.
// The header's own file comment explains the thing.
#include "world/status_effects.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

HoldResult EffectHolder::hold(StatusEffect effect, const StackOrder& order) {
        HoldResult out;
        if (effect.name.empty()) return out;
        if (effect.item) {
            const auto found = std::find_if(effects.begin(), effects.end(),
                                            [&](const StatusEffect& on) { return on.item == effect.item; });
            if (found == effects.end()) return out;
            *found = effect;
            out.changed.push_back(effect);
            return out;
        }
        const auto now = effect.applied;
        const auto length = effect.expires.time_since_epoch().count() ? effect.expires - now
                                                                      : std::chrono::steady_clock::duration{};
        // An entry `take_off` has already doomed -- its own clock stamped
        // to before now, waiting only for the next `expire` pass to reap it
        // -- is not standing for a fresh application to find or count
        // against a limit. Without this, a record removed and re-applied in
        // the same call (`EffectEngine::apply_hit`/`fire`: `remove_after_hit`
        // then `put_on`) finds that same doomed entry as `same`'s match,
        // stacks onto it, and the clock never restarts for an infinite
        // record -- so the whole thing, old stacks and the fresh one alike,
        // is reaped whole on the next tick instead of standing anew
        // (docs/open-defects.md, "`take_off` leaves the entry standing
        // until the next tick").
        const auto stale = [&](const StatusEffect& on) {
            return on.expires.time_since_epoch().count() && on.expires <= now;
        };
        // The same effect: the same record, and the same instigator when
        // the record compares sources (protocol-ref, protocol-ref). By record
        // alone, not by effect group: whether a group's members count as
        // one another is not read (docs/open-defects.md).
        const auto same = [&](const StatusEffect& on) {
            if (stale(on)) return false;
            const bool record = effect.record ? on.record == effect.record : on.name == effect.name;
            return record && (!order.compare_source || on.instigator == effect.instigator);
        };
        // What counts against the limits: the client's count, which is the
        // record or its group and never asks who put an entry on.
        const auto counts = [&](const StatusEffect& on) {
            if (stale(on)) return false;
            if (effect.record ? on.record == effect.record : on.name == effect.name) return true;
            return std::find(order.kin.begin(), order.kin.end(), on.record) != order.kin.end();
        };
        int standing = 0;
        for (const auto& on : effects) if (counts(on)) standing += on.stacks;
        const int count = std::max(order.count, 1);
        const bool limited = order.global_limit > 0;
        const auto add = [&](int stacks) {
            auto fresh = effect;
            fresh.stacks = 1;
            restack(fresh, stacks, &effect.moved);
            fresh.item = ++next_item;
            effects.push_back(fresh);
            out.added.push_back(fresh);
        };
        // Stamps the entry's own reason before it leaves (`StatusEffect::
        // removal_reason`), so `EffectEngine::put_on` can fire its lists by
        // the one mapping `EffectEngine::reason_hits` also serves `expire`
        // and `take_off` with, rather than re-deriving the reason from
        // `order.rule` a second time. One call into `hold` runs exactly one
        // branch below, so every entry a single call takes off shares the
        // one reason that branch names -- never more than one reason for
        // the same call (the extract at protocol-ref,
        // protocol notes).
        const auto take = [&](std::vector<StatusEffect>::iterator at, RemovalReason reason) {
            at->removal_reason = reason;
            out.ended.push_back(*at);
            return effects.erase(at);
        };
        const auto buff_mod_power = [](const StatusEffect& e) -> double {
            double total = 0.0;
            for (const auto& [stat, amount] : e.moved) {
                (void)stat;
                total += std::abs(static_cast<double>(amount));
            }
            return total;
        };
        // Buff strength comparison against a standing copy from another instigator:
        // higher caster_level wins; on equal caster_level, strictly lower stat-mod magnitude loses;
        // equal strength (or same instigator, or unknown caster level with no mod difference) replaces.
        const auto weaker_buff = [&](const StatusEffect& on) -> bool {
            if (!effect.is_buff() || on.instigator == effect.instigator) return false;
            if (effect.caster_level > 0 && on.caster_level > 0 && effect.caster_level != on.caster_level)
                return effect.caster_level < on.caster_level;
            if (!effect.moved.empty() && !on.moved.empty()) {
                const double incoming_power = buff_mod_power(effect);
                const double standing_power = buff_mod_power(on);
                if (incoming_power + 1e-4 < standing_power) return true;
            }
            return false;
        };
        const auto stronger_buff = [&](const StatusEffect& on) -> bool {
            if (!effect.is_buff() || on.instigator == effect.instigator) return false;
            if (effect.caster_level > 0 && on.caster_level > 0 && effect.caster_level != on.caster_level)
                return effect.caster_level > on.caster_level;
            if (!effect.moved.empty() && !on.moved.empty()) {
                const double incoming_power = buff_mod_power(effect);
                const double standing_power = buff_mod_power(on);
                if (incoming_power > standing_power + 1e-4) return true;
            }
            return false;
        };

        switch (order.rule) {
        case StackRule::OverrideAlways: {
            // Single-slot effects (`global_limit == 1`, e.g. Enchant Weapon, Bless Weapon,
            // Thorns, Regeneration, or `Status_Blinded` debuffs with `global_stack_limit: 1`)
            // enforce at most one active copy across all instigators and all records in the
            // effect group (`counts`). Buffs preserve the stronger caster; debuffs replace.
            const bool single_slot = !effect.granted && order.global_limit == 1;
            const auto matches = [&](const StatusEffect& on) { return single_slot ? counts(on) : same(on); };
            for (const auto& on : effects) {
                if (matches(on) && weaker_buff(on)) return out;
            }
            // RemoveEffectByGuid[AndInstigator] with reason 3, `NoApplyHits`
            // (protocol-ref, protocol-ref): fires no reason list at all.
            for (auto at = effects.begin(); at != effects.end();) {
                if (matches(*at)) {
                    if (counts(*at)) standing -= at->stacks;
                    at = take(at, RemovalReason::NoApplyHits);
                } else {
                    ++at;
                }
            }
            const int add_stacks = std::max(order.land_stacks, 1);
            if (limited && !single_slot) {
                for (auto at = effects.begin(); at != effects.end() && standing + add_stacks > order.global_limit;) {
                    if (!counts(*at)) { ++at; continue; }
                    standing -= at->stacks;
                    at = take(at, RemovalReason::NoApplyHits);
                }
            }
            add(add_stacks);
            return out;
        }
        case StackRule::StackSeparate:
            // Not `standing + count`, as the oldest-out and no-match checks
            // are: this branch of the client's compares only what stands
            // (protocol-ref) and reads N after it, as its loop's
            // count (protocol-ref). The add it loops over, protocol-ref, reads
            // neither the limit nor the count, to its end at protocol-ref.
            if (limited && standing > order.global_limit) return out;
            for (int one = 0; one < count; ++one) add(1);
            return out;
        case StackRule::OverrideOldest:
            // The oldest of what counts, group-wide. The client removes the
            // excess through RemoveEffectByGuid with the record's own guid
            // (protocol-ref), whose body is not read: whether it reaches the
            // group's other records is this server's reading. Reason 1,
            // `Removed` (protocol-ref).
            if (limited)
                for (auto at = effects.begin(); at != effects.end() && standing + count > order.global_limit;) {
                    if (!counts(*at)) { ++at; continue; }
                    standing -= at->stacks;
                    at = take(at, RemovalReason::Removed);
                }
            for (int one = 0; one < count; ++one) add(1);
            return out;
        case StackRule::OverrideDuration:
        case StackRule::StackInPlace:
            break;
        }

        const bool single_buff_duration =
            order.rule == StackRule::OverrideDuration && !effect.granted && effect.is_buff() && order.global_limit == 1;
        const auto first = std::find_if(effects.begin(), effects.end(),
                                        [&](const StatusEffect& on) { return single_buff_duration ? counts(on) : same(on); });
        if (first == effects.end()) {
            // N and what already counts -- another caster's, a group
            // member's -- past the limit is refused (protocol-ref).
            //
            // N is first held to the global limit, which is this server's
            // reading and not the code's: the check at protocol-ref reads N
            // raw from [rbp+0x1a8], a stack argument the function never
            // writes, and the code that turns a StackCount into that N is
            // unread (protocol-ref's one caller is protocol-ref, inside the
            // thunk protocol-ref, which nothing calls directly). Taken raw,
            // `Status_Staggered` (StackInPlace, global limit 1) would never
            // land from the three hits that give it: `Tank_GroundPound_Hit`
            // asks 100 stacks, `Tank_Charge_Knockback_Hit` 10 and
            // `Fighter_Passive_FormOfTheAvalanche_Relentless` 3 and up.
            // Designers writing 100 against a limit of one, the in-place
            // path's own min(N, limit - stacks) and the add path reading the
            // limit again at protocol-ref, result unused, all
            // say N is held somewhere; until the caller is read, it is held
            // here (docs/open-defects.md, "Effect stacking").
            const int held = limited ? std::min(count, order.global_limit) : count;
            if (limited && standing + held > order.global_limit) return out;
            add(order.rule == StackRule::StackInPlace ? held : 1);
            return out;
        }
        if (order.rule == StackRule::OverrideDuration) {
            if (weaker_buff(*first)) return out;
            const bool strictly_stronger = stronger_buff(*first);
            // Replaced when stronger, or (at equal strength / non-buffs) when the new one would end later
            // than the standing one. An effect without an end is never the longer one unless strictly stronger.
            // RemoveEffectAtIndex with reason 0, `Expired` (xor r9d,r9d at protocol-ref).
            if (!strictly_stronger) {
                if (order.infinite || !first->expires.time_since_epoch().count()) return out;
                if (!(now + length > first->expires)) return out;
            }
            take(first, RemovalReason::Expired);
            add(1);
            return out;
        }

        // StackInPlace, onto the entry there.
        auto& on = *first;
        const auto restart = [&] {
            on.applied = now;
            on.expires = length.count() ? now + length : std::chrono::steady_clock::time_point{};
            out.clock_restarted = length.count() > 0;
        };
        // The new applier is the entry's instigator from here on
        // (protocol-ref writes InstigatorGuid); the ability and the charge
        // go with it, so the next tick is confirmed under the right use.
        const auto from = [&] {
            on.instigator = effect.instigator;
            on.source_ability = effect.source_ability;
            on.charge = effect.charge;
            on.origin_reaction = effect.origin_reaction;
        };
        if (on.stacks < order.in_place_limit) {
            // Below the limit: more stacks, by N but never past the global
            // limit; the new instigator; and the clock unless it is never
            // refreshed (protocol-ref, protocol-ref).
            if (!limited || on.stacks < order.global_limit)
                out.grew = restack(on, on.stacks + (limited ? std::min(count, order.global_limit - on.stacks) : count),
                                   &effect.moved);
            from();
            if (!order.infinite && order.refresh != StackRefresh::NeverRefresh) restart();
            out.changed.push_back(on);
            return out;
        }
        if (order.infinite) return out;
        switch (order.refresh) {
        case StackRefresh::AlwaysRefresh:
            // At the limit: one stack off and one on, and the clock again
            // (protocol-ref). A single stack is the entry
            // itself, so that one comes off and a new one goes on --
            // RemoveEffectStacks with reason 1, `Removed` (protocol-ref).
            if (on.stacks > 1) {
                from();
                restart();
                // The stack that comes off takes its own shield with it,
                // and the one that goes on holds its own (`renew_newest`).
                out.grew = renew_newest(on, effect.moved);
                out.changed.push_back(on);
                return out;
            }
            take(first, RemovalReason::Removed);
            add(1);
            return out;
        case StackRefresh::ExtendDuration: {
            // What is left, plus the extension, never past the maximum; the
            // clock restarts from now with that as its length (protocol-ref..
            // protocol-ref). The stacks stay what they are.
            if (!on.expires.time_since_epoch().count()) return out;
            const double left = std::max(0.0, std::chrono::duration<double>(on.expires - now).count());
            const double seconds = std::min(left + order.extension, order.extended_maximum);
            on.applied = now;
            on.expires = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                   std::chrono::duration<double>(seconds));
            out.changed.push_back(on);
            out.extended_by = order.extension;
            out.remaining_before = left;
            return out;
        }
        case StackRefresh::RefreshUntilLimit:
        case StackRefresh::NeverRefresh:
            return out;
        }
        return out;
}

std::vector<StatusEffect> EffectHolder::reap(std::chrono::steady_clock::time_point now, bool alive) {
        std::vector<StatusEffect> out;
        auto kept = effects.begin();
        for (auto& effect : effects) {
            const auto over = effect.expires.time_since_epoch().count() && effect.expires <= now;
            if (over || (!alive && !effect.survives_death())) out.push_back(effect);
            else *kept++ = effect;
        }
        effects.erase(kept, effects.end());
        return out;
}

std::vector<StatusEffect> EffectHolder::due(std::chrono::steady_clock::time_point now) {
        std::vector<StatusEffect> out;
        for (auto& effect : effects) {
            if (!(effect.tick_seconds > 0)) continue;
            if (!effect.next_tick.time_since_epoch().count() || effect.next_tick > now) continue;
            out.push_back(effect);
            effect.last_tick = now;
            ++effect.ticks;
            effect.next_tick = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                         std::chrono::duration<double>(effect.tick_seconds));
        }
        return out;
}

bool EffectHolder::any_over(std::chrono::steady_clock::time_point now) const {
        return std::any_of(effects.begin(), effects.end(), [&](const StatusEffect& effect) {
            return effect.expires.time_since_epoch().count() && effect.expires <= now;
        });
}

bool EffectHolder::any_due(std::chrono::steady_clock::time_point now) const {
        return std::any_of(effects.begin(), effects.end(), [&](const StatusEffect& effect) {
            return effect.tick_seconds > 0 && effect.next_tick.time_since_epoch().count() && effect.next_tick <= now;
        });
}

}  // namespace aoc::world
