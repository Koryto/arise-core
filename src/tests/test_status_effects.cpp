// What one application does to the list one combatant keeps: the five stacking
// rules of EffectHolder::hold, the expiry and tick passes, and the door
// CompositeEffectWorld puts several worlds behind.
#include "world/status_effects.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using aoc::world::CompositeEffectWorld;
using aoc::world::EffectHolder;
using aoc::world::EffectTargetView;
using aoc::world::HoldResult;
using aoc::world::IEffectWorld;
using aoc::world::NpcEffect;
using aoc::world::RemovalReason;
using aoc::world::StackOrder;
using aoc::world::StackRefresh;
using aoc::world::StackRule;
using aoc::world::StatusEffect;
using Clock = std::chrono::steady_clock;
using TP = Clock::time_point;

namespace {

// A world behind the door: it knows a set of actors and answers for them, so
// the routing (which world an actor belongs to) can be told from the writing.
struct FakeWorld : IEffectWorld {
    std::vector<uint64_t> known;
    bool standing = true;
    uint64_t id = 1;   // the actor id this world stamps on its own answers
    float health = 0.0f;
    float stat_value = 0.0f;
    float move_result = 0.0f, move_by = 0.0f;
    float restore_result = 0.0f, restore_amount = 0.0f;
    mutable int view_calls = 0;
    int move_calls = 0, hold_calls = 0, restore_calls = 0;
    uint64_t last_actor = 0;
    EffectHolder holder;

    bool holds(uint64_t actor) const {
        return std::find(known.begin(), known.end(), actor) != known.end();
    }
    std::optional<EffectTargetView> view(uint64_t actor) const override {
        ++view_calls;
        if (!holds(actor)) return std::nullopt;
        EffectTargetView out;
        out.health = health;
        out.max_health = health * 2.0f;
        out.level = 7;
        out.elite_rank = 0;
        out.effects = holder.effects;
        const float value = stat_value;
        out.stat = [value](const std::string&) { return value; };
        return out;
    }
    bool alive(uint64_t actor) const override { return holds(actor) && standing; }
    float move_stat(uint64_t actor, const std::string& stat, float by,
                    std::optional<float> low, std::optional<float> high) override {
        ++move_calls;
        last_actor = actor;
        move_by = by;
        return move_result;
    }
    HoldResult hold_effect(uint64_t actor, StatusEffect effect, const StackOrder& order = {}) override {
        ++hold_calls;
        last_actor = actor;
        return holder.hold(std::move(effect), order);
    }
    float restore(uint64_t actor, float amount) override {
        ++restore_calls;
        last_actor = actor;
        restore_amount = amount;
        return restore_result;
    }
    std::vector<std::pair<uint64_t, StatusEffect>> expired(TP now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> out;
        for (auto& effect : holder.reap(now, true)) out.emplace_back(id, effect);
        return out;
    }
    std::vector<std::pair<uint64_t, StatusEffect>> due_ticks(TP now) override {
        std::vector<std::pair<uint64_t, StatusEffect>> out;
        for (auto& effect : holder.due(now)) out.emplace_back(id, effect);
        return out;
    }
};

}  // namespace

int main() {
    // Fixed points on the steady clock. Nothing here reads the real clock: a
    // default-constructed time_point is epoch zero, and the module reads
    // `time_since_epoch().count() == 0` as "no end", so the base has to be
    // some whole number of seconds off the epoch.
    const TP t0 = TP(std::chrono::seconds(1000));
    const TP zero = TP();
    const auto left = [](const StatusEffect& on, TP at) {
        return std::chrono::duration<double>(on.expires - at).count();
    };

    // ---- the enums, in the order the client numbers them ----
    // The header cites ERemoveEffectReason (client type layout
    // 9167-9173), EEffectStackingType (the switch at protocol-ref and
    // protocol-ref) and EEffectStackDurationType (protocol-ref).
    assert(static_cast<uint8_t>(RemovalReason::Expired) == 0);
    assert(static_cast<uint8_t>(RemovalReason::Removed) == 1);
    assert(static_cast<uint8_t>(RemovalReason::Consumed) == 2);
    assert(static_cast<uint8_t>(RemovalReason::NoApplyHits) == 3);
    assert(static_cast<uint8_t>(StackRule::OverrideAlways) == 0);
    assert(static_cast<uint8_t>(StackRule::OverrideDuration) == 1);
    assert(static_cast<uint8_t>(StackRule::StackSeparate) == 2);
    assert(static_cast<uint8_t>(StackRule::StackInPlace) == 3);
    assert(static_cast<uint8_t>(StackRule::OverrideOldest) == 4);
    assert(static_cast<uint8_t>(StackRefresh::NeverRefresh) == 0);
    assert(static_cast<uint8_t>(StackRefresh::AlwaysRefresh) == 1);
    assert(static_cast<uint8_t>(StackRefresh::RefreshUntilLimit) == 2);
    assert(static_cast<uint8_t>(StackRefresh::ExtendDuration) == 3);

    // ---- what an effect, an order and a result are before anything acts ----
    StatusEffect fresh;
    assert(fresh.name.empty() && fresh.record == 0 && fresh.instigator.empty());
    assert(fresh.applied == zero && fresh.expires == zero);
    assert(fresh.removal_reason == RemovalReason::Expired);
    assert(fresh.source_ability == 0 && fresh.charge == 1.0f);
    assert(fresh.tags.empty() && fresh.tick_seconds == 0.0);
    assert(fresh.next_tick == zero && fresh.last_tick == zero);
    assert(fresh.item == 0 && fresh.moved.empty() && !fresh.granted);
    assert(fresh.stacks == 1);

    StackOrder order;
    assert(order.rule == StackRule::OverrideAlways);
    assert(order.refresh == StackRefresh::AlwaysRefresh);
    assert(!order.compare_source);
    assert(order.global_limit == 0 && order.in_place_limit == 0);
    assert(order.count == 1);
    assert(order.extension == 0.0 && order.extended_maximum == 0.0);
    assert(!order.infinite && order.kin.empty());

    HoldResult none;
    assert(none.ended.empty() && none.added.empty() && none.changed.empty());
    assert(!none.landed());
    assert(none.item() == 0);
    // Took something off and put nothing on: a refusal, and no item id.
    HoldResult only_ended;
    only_ended.ended.push_back(fresh);
    assert(!only_ended.landed() && only_ended.item() == 0);
    // The item is the last one added, else the last one changed.
    HoldResult two_added;
    StatusEffect a1, a2, c1;
    a1.item = 4; a2.item = 9; c1.item = 12;
    two_added.added.push_back(a1);
    two_added.added.push_back(a2);
    two_added.changed.push_back(c1);
    assert(two_added.landed() && two_added.item() == 9);
    HoldResult one_changed;
    one_changed.changed.push_back(c1);
    assert(one_changed.landed() && one_changed.item() == 12);
    HoldResult both;
    both.added.push_back(c1);
    both.changed.push_back(a2);
    assert(both.item() == 12);   // an added entry is preferred to a changed one

    // ---- what an expression is shown of the combatant ----
    EffectTargetView seen;
    assert(seen.health == 0.0f && seen.max_health == 0.0f);
    assert(seen.level == 1 && seen.elite_rank == 0);
    assert(seen.effects.empty() && !seen.stat);
    assert(!seen.alignments.has_value() && seen.default_outgoing == 0);
    // No stat source: the question is refused with a zero, not a guess.
    assert(seen.stat_of("MagicalMitigation") == 0.0f);
    seen.stat = [](const std::string& name) { return name == "MagicalMitigation" ? 0.15f : 2.5f; };
    assert(seen.stat_of("MagicalMitigation") == 0.15f);
    assert(seen.stat_of("Health") == 2.5f);

    // ---- hold(): the two early returns, in the order the code takes them ----
    {
        // A record nothing looks up by cannot be applied at all, and nothing
        // is handed out: not even an entry id.
        EffectHolder h;
        const auto out = h.hold(StatusEffect{});
        assert(!out.landed() && out.item() == 0);
        assert(out.ended.empty() && out.added.empty() && out.changed.empty());
        assert(h.effects.empty() && h.next_item == 0);
    }
    {
        // An effect that already carries an entry id is not an application:
        // it replaces that entry exactly, which is how the engine sets a
        // clock to now to take it off.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect e{"Status_Shocked", 0x1001, "player", t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(e, separate);
        assert(first.added.size() == 1 && first.added[0].item == 1);
        assert(first.added[0].stacks == 1 && first.added[0].name == "Status_Shocked");
        assert(first.landed() && first.item() == 1);
        assert(h.effects.size() == 1 && h.next_item == 1);

        StatusEffect swap = e;
        swap.item = 1;
        swap.stacks = 4;
        swap.name = "Status_Renamed";
        swap.instigator = "other";
        const auto changed = h.hold(swap, separate);
        assert(changed.added.empty() && changed.changed.size() == 1 && changed.ended.empty());
        assert(changed.changed[0] == swap);
        assert(h.effects.size() == 1 && h.effects[0] == swap);
        assert(changed.landed() && changed.item() == 1);
        assert(h.next_item == 1);   // a replacement hands out no new id

        // An id nothing stands under: found by nothing, changed nothing.
        StatusEffect orphan = e;
        orphan.item = 99;
        const auto lost = h.hold(orphan, separate);
        assert(!lost.landed() && lost.item() == 0);
        assert(lost.added.empty() && lost.changed.empty() && lost.ended.empty());
        assert(h.effects.size() == 1 && h.effects[0] == swap);

        // The empty name is refused before the id is even looked at.
        StatusEffect blank = swap;
        blank.name.clear();
        assert(!h.hold(blank, separate).landed());
        assert(h.effects[0] == swap);
    }
    {
        // An entry `take_off` has already doomed -- its clock stamped to
        // before this application -- is neither matched nor counted against
        // a limit, so a record removed and applied again in the same call
        // stands anew instead of stacking onto the corpse.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect doomed{"Status_Burning", 0x2001, "player",
                                  t0 - std::chrono::seconds(2), t0};
        assert(h.hold(doomed, separate).added.size() == 1);
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.in_place_limit = 5;
        in_place.count = 2;
        StatusEffect again = doomed;
        again.applied = t0;
        again.expires = t0 + std::chrono::seconds(6);
        const auto out = h.hold(again, in_place);
        assert(out.added.size() == 1 && out.added[0].item == 2);
        assert(out.added[0].stacks == 2 && out.ended.empty());
        assert(h.effects.size() == 2);
    }

    // ---- hold(): OverrideAlways ----
    {
        // RemoveEffectByGuid[AndInstigator] with reason 3, `NoApplyHits`
        // (protocol-ref, protocol-ref): fires no reason list at all, and one
        // new entry of one stack goes on however many came off.
        EffectHolder h;
        StackOrder always;
        always.rule = StackRule::OverrideAlways;
        always.compare_source = true;
        const StatusEffect mine{"Status_Glee", 0x3001, "player", t0, t0 + std::chrono::seconds(6)};
        StatusEffect theirs = mine;
        theirs.instigator = "other";
        const StatusEffect shell{"Status_Shell", 0x3002, "other", t0, t0 + std::chrono::seconds(6)};
        h.hold(mine, always);
        h.hold(theirs, always);
        h.hold(shell, always);
        assert(h.effects.size() == 3);
        assert(h.effects[0].item == 1 && h.effects[1].item == 2 && h.effects[2].item == 3);

        StatusEffect application = mine;
        application.stacks = 5;
        const auto out = h.hold(application, always);
        assert(out.ended.size() == 1 && out.ended[0].item == 1);
        assert(out.ended[0].removal_reason == RemovalReason::NoApplyHits);
        assert(out.changed.empty() && out.added.size() == 1 && out.added[0].item == 4);
        assert(out.added[0].stacks == 1);
        assert(out.landed() && out.item() == 4);
        assert(h.effects.size() == 3);
        assert(h.effects[0].item == 2 && h.effects[1].item == 3 && h.effects[2].item == 4);

        // Sources no longer compared: every entry of the record comes off,
        // the other record's entry does not.
        always.compare_source = false;
        const auto both = h.hold(application, always);
        assert(both.ended.size() == 2);
        assert(both.ended[0].item == 2 && both.ended[1].item == 4);
        assert(both.ended[0].removal_reason == RemovalReason::NoApplyHits);
        assert(both.added.size() == 1 && both.added[0].item == 5);
        assert(h.effects.size() == 2);
        assert(h.effects[0].item == 3 && h.effects[0].record == 0x3002);
        assert(h.effects[1].item == 5 && h.effects[1].record == 0x3001);
    }

    // ---- hold(): single-slot buffs (Enchant Weapon, Bless Weapon, Thorns, Regeneration, Strider) ----
    {
        // 1. Grouped single-slot buffs (Mage_EnchantWeapon_Fire vs _Ice across casters) never stack:
        //    stronger caster level overwrites weaker, weaker is refused, equal level replaces.
        EffectHolder h;
        StackOrder enchant;
        enchant.rule = StackRule::OverrideAlways;
        enchant.global_limit = 1;
        enchant.compare_source = false;
        enchant.kin = {0x9001, 0x9002};

        StatusEffect fire_lv20{"Mage_EnchantWeapon_Fire", 0x9001, "mage_a", t0, t0 + std::chrono::seconds(3600)};
        fire_lv20.category = "EEffectCategory::EFFECT_Buff";
        fire_lv20.caster_level = 20;
        assert(h.hold(fire_lv20, enchant).landed() && h.effects.size() == 1);

        // Weaker level-10 Mage casting Ice sibling is refused; level-20 Fire stays intact.
        StatusEffect ice_lv10{"Mage_EnchantWeapon_Ice", 0x9002, "mage_b", t0 + std::chrono::seconds(5),
                              t0 + std::chrono::seconds(3605)};
        ice_lv10.category = "EEffectCategory::EFFECT_Buff";
        ice_lv10.caster_level = 10;
        const auto refused = h.hold(ice_lv10, enchant);
        assert(!refused.landed() && refused.ended.empty() && h.effects.size() == 1);
        assert(h.effects[0].record == 0x9001 && h.effects[0].instigator == "mage_a");

        // Equal level-20 Mage casting Ice sibling replaces Fire; still only 1 copy.
        StatusEffect ice_lv20 = ice_lv10;
        ice_lv20.caster_level = 20;
        const auto tied = h.hold(ice_lv20, enchant);
        assert(tied.landed() && tied.ended.size() == 1 && tied.ended[0].record == 0x9001 && h.effects.size() == 1);
        assert(h.effects[0].record == 0x9002 && h.effects[0].instigator == "mage_b");

        // Stronger level-25 Mage casting Fire overwrites level-20 Ice; still only 1 copy.
        StatusEffect fire_lv25 = fire_lv20;
        fire_lv25.instigator = "mage_c";
        fire_lv25.caster_level = 25;
        const auto stronger = h.hold(fire_lv25, enchant);
        assert(stronger.landed() && stronger.ended.size() == 1 && stronger.ended[0].record == 0x9002 && h.effects.size() == 1);
        assert(h.effects[0].record == 0x9001 && h.effects[0].instigator == "mage_c" && h.effects[0].caster_level == 25);

        // 2. Single-slot compare_source=true buffs (Ranger_Thorns / Ranger_Regeneration / Bard_ResonantWeapon)
        //    never stack multiple copies from different casters; stronger wins, equal replaces.
        EffectHolder h2;
        StackOrder thorns;
        thorns.rule = StackRule::OverrideAlways;
        thorns.global_limit = 1;
        thorns.compare_source = true;

        StatusEffect thorns_a{"Ranger_Thorns", 0x9101, "ranger_a", t0, t0 + std::chrono::seconds(900)};
        thorns_a.category = "EEffectCategory::EFFECT_Buff";
        thorns_a.caster_level = 25;
        thorns_a.moved = {{"HealthRegen", 50.0f}};
        assert(h2.hold(thorns_a, thorns).landed() && h2.effects.size() == 1);

        // Same level but weaker stat-mod power from another caster is refused.
        StatusEffect thorns_weak = thorns_a;
        thorns_weak.instigator = "ranger_b";
        thorns_weak.moved = {{"HealthRegen", 30.0f}};
        assert(!h2.hold(thorns_weak, thorns).landed() && h2.effects.size() == 1);
        assert(h2.effects[0].instigator == "ranger_a");

        // Equal level and equal power replaces cleanly (no duplicate).
        StatusEffect thorns_eq = thorns_a;
        thorns_eq.instigator = "ranger_c";
        const auto eq = h2.hold(thorns_eq, thorns);
        assert(eq.landed() && eq.ended.size() == 1 && h2.effects.size() == 1 && h2.effects[0].instigator == "ranger_c");

        // 3. Single-slot OverrideDuration grouped buffs (Ranger_Strider / Ranger_PartyStride):
        //    stronger overwrites weaker even with shorter duration; weaker is refused even with longer duration.
        EffectHolder h3;
        StackOrder stride;
        stride.rule = StackRule::OverrideDuration;
        stride.global_limit = 1;
        stride.kin = {0x9201, 0x9202};

        StatusEffect strider_lv25{"Ranger_Strider", 0x9201, "ranger_a", t0, t0 + std::chrono::seconds(900)};
        strider_lv25.category = "EEffectCategory::EFFECT_Buff";
        strider_lv25.caster_level = 25;
        assert(h3.hold(strider_lv25, stride).landed() && h3.effects.size() == 1);

        StatusEffect party_lv10{"Ranger_PartyStride", 0x9202, "ranger_b", t0 + std::chrono::seconds(100),
                                t0 + std::chrono::seconds(1000)};
        party_lv10.category = "EEffectCategory::EFFECT_Buff";
        party_lv10.caster_level = 10;
        assert(!h3.hold(party_lv10, stride).landed() && h3.effects.size() == 1 && h3.effects[0].record == 0x9201);

        StatusEffect party_lv25 = party_lv10;
        party_lv25.caster_level = 25;
        assert(h3.hold(party_lv25, stride).landed() && h3.effects.size() == 1 && h3.effects[0].record == 0x9202);

        // 4. Stackable buffs MUST stay stackable:
        //    (a) Multi-caster OverrideAlways with global_limit > 1 and compare_source = true (e.g. Cleric HoTs/Barrier/Beacon).
        EffectHolder h4;
        StackOrder multi_hot;
        multi_hot.rule = StackRule::OverrideAlways;
        multi_hot.global_limit = 50;
        multi_hot.compare_source = true;
        StatusEffect hot_a{"Cleric_Devotion_HoT", 0x9301, "cleric_a", t0, t0 + std::chrono::seconds(21)};
        hot_a.category = "EEffectCategory::EFFECT_Buff";
        hot_a.caster_level = 25;
        StatusEffect hot_b = hot_a;
        hot_b.instigator = "cleric_b";
        hot_b.caster_level = 10;
        assert(h4.hold(hot_a, multi_hot).landed() && h4.hold(hot_b, multi_hot).landed());
        assert(h4.effects.size() == 2);

        // 5. Single-slot debuffs (`Status_Blinded`, `STACK_OverrideAlways`, `compare_source = true`,
        //    `global_limit = 1`) must NOT stack across multiple instigators (e.g. multiple Bats/Crabs).
        EffectHolder h_blind;
        StackOrder blind;
        blind.rule = StackRule::OverrideAlways;
        blind.global_limit = 1;
        blind.compare_source = true;
        StatusEffect blind_bat1{"Status_Blinded", 0x9401, "bat_1", t0, t0 + std::chrono::seconds(6)};
        blind_bat1.category = "EEffectCategory::EFFECT_Debuff";
        StatusEffect blind_bat2 = blind_bat1;
        blind_bat2.instigator = "bat_2";
        blind_bat2.expires = t0 + std::chrono::seconds(8);
        assert(h_blind.hold(blind_bat1, blind).landed() && h_blind.effects.size() == 1);
        const auto second_blind = h_blind.hold(blind_bat2, blind);
        assert(second_blind.landed() && second_blind.ended.size() == 1 && h_blind.effects.size() == 1);
        assert(h_blind.effects[0].instigator == "bat_2");

        //    (b) StackInPlace multi-stack buffs (e.g. Bard_Inspiration / Cleric_Conviction) keep climbing.
        EffectHolder h5;
        StackOrder in_place_buff;
        in_place_buff.rule = StackRule::StackInPlace;
        in_place_buff.refresh = StackRefresh::AlwaysRefresh;
        in_place_buff.global_limit = 5;
        in_place_buff.in_place_limit = 5;
        in_place_buff.compare_source = true;
        StatusEffect conv{"Cleric_Conviction", 0x9302, "cleric_a", t0, t0 + std::chrono::seconds(30)};
        conv.category = "EEffectCategory::EFFECT_Buff";
        conv.caster_level = 20;
        assert(h5.hold(conv, in_place_buff).landed() && h5.effects[0].stacks == 1);
        assert(h5.hold(conv, in_place_buff).landed() && h5.effects[0].stacks == 2);

        //    (c) StackSeparate multi-instance buffs (e.g. Bard_Scorn) keep adding separate entries.
        EffectHolder h6;
        StackOrder separate_buff;
        separate_buff.rule = StackRule::StackSeparate;
        separate_buff.global_limit = 50;
        separate_buff.compare_source = true;
        StatusEffect scorn_a{"Bard_Scorn", 0x9303, "bard_a", t0, t0 + std::chrono::seconds(30)};
        scorn_a.category = "EEffectCategory::EFFECT_Buff";
        scorn_a.caster_level = 25;
        StatusEffect scorn_b = scorn_a;
        scorn_b.instigator = "bard_b";
        scorn_b.caster_level = 10;
        assert(h6.hold(scorn_a, separate_buff).landed() && h6.hold(scorn_b, separate_buff).landed());
        assert(h6.effects.size() == 2);
    }

    // ---- hold(): StackSeparate ----
    {
        // The branch compares only what stands (`standing > limit`, not
        // `standing + count > limit`): a fourth snare beside three lands, a
        // fifth does not.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        separate.refresh = StackRefresh::NeverRefresh;
        separate.global_limit = 3;
        separate.in_place_limit = 3;
        const StatusEffect snare{"Status_Snared", 0x5429e4a84ad887d7, "player",
                                 t0, t0 + std::chrono::seconds(8)};
        int landed = 0;
        for (int cast = 0; cast < 5; ++cast) {
            const auto out = h.hold(snare, separate);
            if (out.landed()) ++landed;
        }
        assert(landed == 4);
        assert(h.effects.size() == 4);
        for (size_t i = 0; i < h.effects.size(); ++i)
            assert(h.effects[i].item == static_cast<uint32_t>(i + 1));
        const auto refused = h.hold(snare, separate);
        assert(!refused.landed() && refused.item() == 0);
        assert(refused.added.empty() && refused.ended.empty() && refused.changed.empty());
        assert(h.effects.size() == 4 && h.next_item == 4);

        // N at once is N entries, each of one stack of its own.
        EffectHolder leapt;
        separate.count = 3;
        const auto three = leapt.hold(snare, separate);
        assert(three.added.size() == 3 && three.landed());
        assert(three.added[0].item == 1 && three.added[1].item == 2 && three.added[2].item == 3);
        for (const auto& on : three.added) assert(on.stacks == 1);
        // Three standing is not more than three, so a second Leapstrike
        // lands whole beside it; six is, and a third is refused.
        const auto again = leapt.hold(snare, separate);
        assert(again.added.size() == 3 && again.ended.empty());
        assert(!leapt.hold(snare, separate).landed());
        assert(leapt.effects.size() == 6);

        // A limit of zero or less is no limit at all.
        EffectHolder endless;
        separate.global_limit = 0;
        separate.count = 1;
        for (int cast = 0; cast < 5; ++cast) assert(endless.hold(snare, separate).landed());
        assert(endless.effects.size() == 5);
        // N is held to at least one, whatever the caller asked for.
        EffectHolder one;
        separate.count = 0;
        assert(one.hold(snare, separate).added.size() == 1);
        separate.count = -4;
        assert(one.hold(snare, separate).added.size() == 1);
        assert(one.effects.size() == 2);
    }

    // ---- hold(): OverrideOldest ----
    {
        // The oldest of what counts comes off until N more fit the global
        // limit, with reason 1, `Removed` (protocol-ref).
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect snare{"Status_Snared", 0x4001, "player", t0, t0 + std::chrono::seconds(8)};
        h.hold(snare, separate);
        h.hold(snare, separate);
        h.hold(snare, separate);
        assert(h.effects.size() == 3);

        StackOrder oldest;
        oldest.rule = StackRule::OverrideOldest;
        oldest.global_limit = 3;
        oldest.count = 1;
        const auto one_off = h.hold(snare, oldest);
        assert(one_off.ended.size() == 1 && one_off.ended[0].item == 1);
        assert(one_off.ended[0].removal_reason == RemovalReason::Removed);
        assert(one_off.added.size() == 1 && one_off.added[0].item == 4);
        assert(one_off.landed() && one_off.item() == 4);
        assert(h.effects.size() == 3);
        assert(h.effects[0].item == 2 && h.effects[1].item == 3 && h.effects[2].item == 4);

        // N is in this branch's check: three more against a limit of three
        // takes all three that stand and lands three.
        StackOrder three_more;
        three_more.rule = StackRule::OverrideOldest;
        three_more.global_limit = 3;
        three_more.count = 3;
        const auto all = h.hold(snare, three_more);
        assert(all.ended.size() == 3);
        assert(all.ended[0].item == 2 && all.ended[1].item == 3 && all.ended[2].item == 4);
        assert(all.added.size() == 3);
        assert(all.added[0].item == 5 && all.added[2].item == 7);
        assert(h.effects.size() == 3 && h.effects[0].item == 5);
    }
    {
        // What counts is the record or its group, never who put an entry on:
        // a sibling of the group is evicted ahead of a stranger of neither,
        // and an entry that counts for nothing is stepped over, not erased.
        EffectHolder h;
        const StatusEffect stranger{"Status_Unrelated", 0x4009, "player", t0, t0 + std::chrono::seconds(8)};
        h.effects.push_back(stranger);
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect note{"Status_Glee", 0x4002, "player", t0, t0 + std::chrono::seconds(8)};
        h.hold(note, separate);
        h.hold(note, separate);
        assert(h.effects.size() == 3);
        assert(h.effects[0].record == 0x4009 && h.effects[0].item == 0);
        assert(h.effects[1].item == 1 && h.effects[2].item == 2);

        StackOrder oldest;
        oldest.rule = StackRule::OverrideOldest;
        oldest.global_limit = 1;
        oldest.count = 1;
        oldest.kin = {0x4002};
        const StatusEffect snare{"Status_Snared", 0x4001, "other", t0, t0 + std::chrono::seconds(8)};
        const auto out = h.hold(snare, oldest);
        assert(out.ended.size() == 2);
        assert(out.ended[0].item == 1 && out.ended[1].item == 2);
        assert(out.ended[0].removal_reason == RemovalReason::Removed);
        assert(out.added.size() == 1 && out.added[0].item == 3);
        assert(h.effects.size() == 2);
        assert(h.effects[0].record == 0x4009 && h.effects[1].item == 3);
    }
    {
        // No global limit: nothing is ever evicted, whatever stands.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect snare{"Status_Snared", 0x4001, "player", t0, t0 + std::chrono::seconds(8)};
        h.hold(snare, separate);
        h.hold(snare, separate);
        StackOrder oldest;
        oldest.rule = StackRule::OverrideOldest;
        oldest.count = 5;
        const auto out = h.hold(snare, oldest);
        assert(out.ended.empty() && out.added.size() == 5);
        assert(h.effects.size() == 7);
    }

    // ---- hold(): OverrideDuration, onto nothing ----
    {
        // With no entry of the record standing, one entry of one stack goes
        // on however many stacks were asked for: N is not this path's stacks.
        EffectHolder h;
        StackOrder duration;
        duration.rule = StackRule::OverrideDuration;
        duration.count = 5;
        const StatusEffect shell{"Status_Shell", 0x5001, "player", t0, t0 + std::chrono::seconds(6)};
        const auto out = h.hold(shell, duration);
        assert(out.added.size() == 1 && out.added[0].stacks == 1);
        assert(out.added[0].item == 1 && out.ended.empty() && out.changed.empty());
        assert(out.landed() && out.item() == 1);
        // StackInPlace is the other path, and it is the one that takes N --
        // each on a holder of its own, since a second application onto what
        // the first left is not the no-match path at all.
        EffectHolder three_stack;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.count = 3;
        assert(three_stack.hold(shell, in_place).added[0].stacks == 3);
        in_place.count = 5;
        in_place.global_limit = 2;
        EffectHolder held_to_limit;
        assert(held_to_limit.hold(shell, in_place).added[0].stacks == 2);
        in_place.global_limit = 0;
        EffectHolder unlimited;
        in_place.count = 7;
        assert(unlimited.hold(shell, in_place).added[0].stacks == 7);
    }

    // ---- hold(): OverrideDuration, onto what is there ----
    {
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        StatusEffect shell{"Status_Shell", 0x5001, "player", t0, t0 + std::chrono::seconds(6)};
        h.hold(shell, separate);
        assert(h.effects.size() == 1 && h.effects[0].item == 1);

        StackOrder duration;
        duration.rule = StackRule::OverrideDuration;
        // Two seconds in, four more asked for: six beats the four that are
        // left, so the entry is replaced with reason 0, `Expired`
        // (protocol-ref), and the new one is an entry of its own.
        StatusEffect later = shell;
        later.applied = t0 + std::chrono::seconds(2);
        later.expires = t0 + std::chrono::seconds(8);
        const auto replaced = h.hold(later, duration);
        assert(replaced.ended.size() == 1 && replaced.ended[0].item == 1);
        assert(replaced.ended[0].removal_reason == RemovalReason::Expired);
        assert(replaced.added.size() == 1 && replaced.added[0].item == 2);
        assert(replaced.changed.empty() && replaced.item() == 2 && replaced.landed());
        assert(h.effects.size() == 1 && h.effects[0].item == 2);
        assert(h.effects[0].applied == t0 + std::chrono::seconds(2));
        assert(h.effects[0].expires == t0 + std::chrono::seconds(8));

        // Ending at the very same moment is not later: refused.
        StatusEffect level = shell;
        level.applied = t0 + std::chrono::seconds(2);
        level.expires = t0 + std::chrono::seconds(8);
        const auto same_end = h.hold(level, duration);
        assert(!same_end.landed() && same_end.added.empty());
        assert(same_end.ended.empty() && same_end.changed.empty());
        assert(h.effects.size() == 1 && h.effects[0].item == 2);

        // One tick earlier still ends sooner: refused.
        StatusEffect shorter = level;
        shorter.expires = t0 + std::chrono::seconds(7);
        assert(!h.hold(shorter, duration).landed());
        assert(h.effects[0].expires == t0 + std::chrono::seconds(8));

        // `bInfiniteDuration` (+0x248) is never the longer one.
        duration.infinite = true;
        StatusEffect endless = level;
        endless.expires = t0 + std::chrono::seconds(600);
        assert(!h.hold(endless, duration).landed());
        assert(h.effects[0].expires == t0 + std::chrono::seconds(8));
        duration.infinite = false;
    }
    {
        // An effect without an end is never replaced, and a new application
        // without an end never replaces one with a length.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        StatusEffect forever{"Status_Sticky", 0x5002, "player", t0, zero};
        h.hold(forever, separate);
        assert(h.effects.size() == 1 && h.effects[0].item == 1);
        StackOrder duration;
        duration.rule = StackRule::OverrideDuration;
        StatusEffect shorter{"Status_Sticky", 0x5002, "player", t0, t0 + std::chrono::seconds(1)};
        const auto out = h.hold(shorter, duration);
        assert(!out.landed() && out.added.empty() && out.ended.empty());
        assert(h.effects.size() == 1 && h.effects[0].expires == zero);
    }

    // ---- hold(): the no-match refusal, and a group's stacks counting ----
    {
        // N and what already counts past the global limit is refused
        // (protocol-ref), and the count is the record's or the
        // group's -- never one source's.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect theirs{"Status_Staggered", 0x633f0dce567b, "other",
                                  t0, t0 + std::chrono::seconds(6)};
        h.hold(theirs, separate);
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::ExtendDuration;
        in_place.extended_maximum = 15;
        in_place.global_limit = 1;
        in_place.compare_source = true;
        in_place.kin = {0x633f0dce567b};
        StatusEffect stagger{"Status_Staggered", 0x633f0dce567b, "player",
                             t0, t0 + std::chrono::seconds(6)};
        const auto refused = h.hold(stagger, in_place);
        assert(!refused.landed() && refused.item() == 0);
        assert(refused.added.empty() && refused.ended.empty() && refused.changed.empty());
        assert(h.effects.size() == 1 && h.effects[0].instigator == "other");
        // One more slot and it lands, even with N held to the limit.
        in_place.global_limit = 2;
        const auto landed = h.hold(stagger, in_place);
        assert(landed.added.size() == 1 && landed.added[0].stacks == 1);
        assert(landed.added[0].item == 2 && h.effects.size() == 2);
    }
    {
        // `Tank_GroundPound_Hit` asks 100 stacks of a record whose global
        // limit is one: N is held to that limit first, and one stack lands.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::ExtendDuration;
        in_place.global_limit = 1;
        in_place.extended_maximum = 15;
        in_place.count = 100;
        const StatusEffect pound{"Status_Staggered", 0x633f0dce567b, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        const auto pounded = h.hold(pound, in_place);
        assert(pounded.added.size() == 1 && pounded.added[0].stacks == 1);
        assert(pounded.added[0].item == 1);
        // At its one stack a second hit does not add one: the extension,
        // what is left plus the amount, never past the maximum.
        in_place.extension = 3;
        const auto again = h.hold(pound, in_place);
        assert(again.item() == pounded.item() && again.changed[0].stacks == 1);
        assert(std::fabs(left(again.changed[0], t0) - 9.0) < 1e-9);
        assert(again.changed[0].applied == t0);
        // 9 + 3 = 12, 12 + 3 = 15, 15 + 3 = 18 -> 15: the maximum holds.
        h.hold(pound, in_place);
        h.hold(pound, in_place);
        h.hold(pound, in_place);
        assert(h.effects.size() == 1 && h.effects[0].stacks == 1);
        assert(std::fabs(left(h.effects[0], t0) - 15.0) < 1e-9);
    }

    // ---- hold(): StackInPlace, below its in-place limit ----
    {
        // `min(N, global_limit - stacks)` at protocol-ref, the newest applier
        // becomes the entry's instigator (protocol-ref), and an AlwaysRefresh
        // record's clock starts again from the new application.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.global_limit = 10;
        in_place.in_place_limit = 10;
        in_place.count = 5;
        StatusEffect shock{"Status_Shocked", 0x5429e3dbe1b60000, "player",
                           t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(shock, in_place);
        assert(first.added.size() == 1 && first.added[0].stacks == 5);
        assert(first.added[0].item == 1 && first.ended.empty() && first.changed.empty());

        in_place.count = 3;
        shock.applied = t0 + std::chrono::seconds(1);
        shock.expires = t0 + std::chrono::seconds(7);
        shock.instigator = "other";
        shock.source_ability = 77;
        shock.charge = 0.5f;
        const auto climbing = h.hold(shock, in_place);
        assert(climbing.changed.size() == 1 && climbing.added.empty() && climbing.ended.empty());
        assert(climbing.changed[0].stacks == 8);
        assert(climbing.changed[0].instigator == "other");
        assert(climbing.changed[0].source_ability == 77);
        assert(climbing.changed[0].charge == 0.5f);
        assert(climbing.changed[0].applied == t0 + std::chrono::seconds(1));
        assert(climbing.changed[0].expires == t0 + std::chrono::seconds(7));
        assert(climbing.clock_restarted);
        assert(climbing.item() == 1 && climbing.landed());
        assert(h.effects.size() == 1 && h.effects[0].stacks == 8);

        // Five more, of which only two fit under a global limit of ten.
        in_place.count = 5;
        shock.applied = t0 + std::chrono::seconds(2);
        shock.expires = t0 + std::chrono::seconds(8);
        const auto capped = h.hold(shock, in_place);
        assert(capped.changed[0].stacks == 10 && capped.clock_restarted);
        assert(capped.changed[0].expires == t0 + std::chrono::seconds(8));
        // And one more still: ten is ten, and the clock still restarts.
        shock.applied = t0 + std::chrono::seconds(3);
        shock.expires = t0 + std::chrono::seconds(9);
        const auto full = h.hold(shock, in_place);
        assert(full.changed[0].stacks == 10 && full.clock_restarted);
        assert(full.changed[0].applied == t0 + std::chrono::seconds(3));
        assert(full.changed[0].expires == t0 + std::chrono::seconds(9));
    }
    {
        // NeverRefresh (protocol-ref): the stacks still climb and the newest
        // applier is still the instigator, but the clock is left alone.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::NeverRefresh;
        in_place.in_place_limit = 10;
        in_place.count = 5;
        const StatusEffect shock{"Status_Shocked", 0x6001, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        h.hold(shock, in_place);
        in_place.count = 2;
        StatusEffect later = shock;
        later.applied = t0 + std::chrono::seconds(1);
        later.expires = t0 + std::chrono::seconds(7);
        later.instigator = "other";
        const auto out = h.hold(later, in_place);
        assert(out.changed[0].stacks == 7);
        assert(out.changed[0].instigator == "other");
        assert(out.changed[0].applied == t0);          // not restarted
        assert(out.changed[0].expires == t0 + std::chrono::seconds(6));
    }
    {
        // An application with no end has no length to restart the clock by,
        // so a refresh clears the entry's end (the code's zero time point).
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.in_place_limit = 10;
        in_place.count = 5;
        StatusEffect shock{"Status_Shocked", 0x6002, "player", t0, t0 + std::chrono::seconds(6)};
        h.hold(shock, in_place);
        in_place.count = 1;
        StatusEffect endless = shock;
        endless.applied = t0 + std::chrono::seconds(1);
        endless.expires = zero;
        const auto out = h.hold(endless, in_place);
        assert(out.changed[0].stacks == 6);
        assert(out.changed[0].applied == t0 + std::chrono::seconds(1));
        assert(out.changed[0].expires == zero);
    }
    {
        // In-place stacks are held to the global limit on their own: a
        // record whose global limit is met takes no more of them, though the
        // instigator changes and the clock still restarts.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.global_limit = 2;
        in_place.in_place_limit = 5;
        in_place.count = 2;
        const StatusEffect shock{"Status_Shocked", 0x6003, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(shock, in_place);
        assert(first.added[0].stacks == 2 && h.effects[0].stacks == 2);
        in_place.count = 3;
        StatusEffect later = shock;
        later.applied = t0 + std::chrono::seconds(1);
        later.expires = t0 + std::chrono::seconds(7);
        later.instigator = "other";
        const auto out = h.hold(later, in_place);
        assert(out.changed.size() == 1 && out.added.empty() && out.ended.empty());
        assert(out.changed[0].stacks == 2);
        assert(out.changed[0].instigator == "other");
        assert(out.changed[0].applied == t0 + std::chrono::seconds(1));
        assert(out.changed[0].expires == t0 + std::chrono::seconds(7));
    }
    {
        // `bInfiniteDuration` is checked before the clock, but only once the
        // entry is at its in-place limit: below it the stacks still climb
        // and the newest applier is still the instigator -- only the clock
        // is left alone.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.in_place_limit = 10;
        in_place.global_limit = 10;
        in_place.count = 5;
        StatusEffect passive{"Passive_Relentless", 0x6004, "player",
                             t0, t0 + std::chrono::seconds(6)};
        passive.granted = true;
        h.hold(passive, in_place);
        assert(h.effects[0].stacks == 5);
        in_place.infinite = true;
        in_place.count = 3;
        StatusEffect again = passive;
        again.applied = t0 + std::chrono::seconds(1);
        again.expires = t0 + std::chrono::seconds(7);
        again.instigator = "other";
        const auto below = h.hold(again, in_place);
        assert(below.changed.size() == 1 && below.added.empty() && below.ended.empty());
        assert(below.landed() && below.item() == 1);
        assert(below.changed[0].stacks == 8);
        assert(below.changed[0].instigator == "other");
        assert(below.changed[0].applied == t0);          // not restarted
        assert(below.changed[0].expires == t0 + std::chrono::seconds(6));
        // At its limit, though, an infinite record is not refreshed,
        // extended or replaced at all.
        in_place.in_place_limit = 5;
        const auto at_limit = h.hold(again, in_place);
        assert(!at_limit.landed() && at_limit.item() == 0);
        assert(at_limit.added.empty() && at_limit.changed.empty() && at_limit.ended.empty());
        assert(h.effects[0].stacks == 8);
        assert(h.effects[0].expires == t0 + std::chrono::seconds(6));
    }

    // ---- hold(): StackInPlace, at its in-place limit ----
    {
        // AlwaysRefresh above one stack: one off and one on, the same entry,
        // the clock again, and the stacks untouched.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.global_limit = 10;
        in_place.in_place_limit = 3;
        in_place.count = 3;
        const StatusEffect shock{"Status_Shocked", 0x7001, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        h.hold(shock, in_place);
        assert(h.effects[0].stacks == 3);
        in_place.count = 1;
        StatusEffect later = shock;
        later.applied = t0 + std::chrono::seconds(1);
        later.expires = t0 + std::chrono::seconds(7);
        later.instigator = "other";
        const auto out = h.hold(later, in_place);
        assert(out.changed.size() == 1 && out.added.empty() && out.ended.empty());
        assert(out.changed[0].stacks == 3);
        assert(out.changed[0].instigator == "other");
        assert(out.changed[0].applied == t0 + std::chrono::seconds(1));
        assert(out.changed[0].expires == t0 + std::chrono::seconds(7));
        assert(out.item() == 1 && out.landed());
        assert(h.effects.size() == 1);
    }
    {
        // A shield per stack (`per_application`, bug #14): Ward's
        // `Weapon_Proc_Ward_TempHealth`, StackInPlace to 2, AlwaysRefresh.
        // Each application holds the amount it brought beside what is left
        // of the last (Ward.pcap pkt 876, 1056), and at the limit the newest
        // stack's -- whatever is left of it -- gives way to the fresh one
        // (pkt 1258). Held once per entry, the second application added no
        // shield and the third left a spent one spent.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.global_limit = 2;
        in_place.in_place_limit = 2;
        StatusEffect armed{"Weapon_Proc_Ward_TempHealth", 0x5429e5d75f2d050a, "player",
                           t0, t0 + std::chrono::seconds(10)};
        armed.moved = {{"TempHealth", 42.46f}};
        armed.per_application = {"TempHealth"};
        const auto first = h.hold(armed, in_place);
        assert(first.added.size() == 1 && first.added[0].moved.size() == 1);
        StatusEffect unarmed = armed;
        unarmed.moved = {{"TempHealth", 21.23f}};
        unarmed.applied = t0 + std::chrono::seconds(3);
        unarmed.expires = unarmed.applied + std::chrono::seconds(10);
        const auto second = h.hold(unarmed, in_place);
        assert(second.changed.size() == 1 && second.changed[0].stacks == 2);
        assert((second.grew == std::vector<std::pair<std::string, float>>{{"TempHealth", 21.23f}}));
        assert((h.effects[0].moved == std::vector<std::pair<std::string, float>>{{"TempHealth", 42.46f},
                                                                               {"TempHealth", 21.23f}}));
        // A blow takes all of the first and 5.49 of the second (the holder's
        // owner spends them in place: `Character::spend_status_shields`).
        h.effects[0].moved[0].second = 0.0f;
        h.effects[0].moved[1].second = 15.74f;
        unarmed.applied = t0 + std::chrono::seconds(6);
        unarmed.expires = unarmed.applied + std::chrono::seconds(10);
        const auto third = h.hold(unarmed, in_place);
        assert(third.changed.size() == 1 && third.changed[0].stacks == 2 && third.ended.empty());
        assert(third.changed[0].applied == t0 + std::chrono::seconds(6));
        assert(third.grew.size() == 2 && third.grew[0].second == -15.74f && third.grew[1].second == 21.23f);
        assert((h.effects[0].moved == std::vector<std::pair<std::string, float>>{{"TempHealth", 0.0f},
                                                                               {"TempHealth", 21.23f}}));
        // Stacks taken off take their own shields, the newest first.
        auto fewer = h.effects[0];
        const auto gave = aoc::world::restack(fewer, 1);
        assert(gave.size() == 1 && gave[0].second == -21.23f && fewer.stacks == 1);
        assert((fewer.moved == std::vector<std::pair<std::string, float>>{{"TempHealth", 0.0f}}));
        // A first application of two stacks holds two shields.
        EffectHolder twice;
        in_place.count = 2;
        const auto both = twice.hold(armed, in_place);
        assert(both.added.size() == 1 && both.added[0].stacks == 2);
        assert((both.added[0].moved == std::vector<std::pair<std::string, float>>{{"TempHealth", 42.46f},
                                                                                 {"TempHealth", 42.46f}}));
        // A stat held once per entry is not repeated: no `per_application`.
        EffectHolder plain;
        in_place.count = 1;
        StatusEffect once = armed;
        once.per_application.clear();
        plain.hold(once, in_place);
        const auto again = plain.hold(once, in_place);
        assert(again.grew.empty() && plain.effects[0].moved.size() == 1);
    }
    {
        // A single stack is the entry itself: it comes off with reason 1,
        // `Removed` (RemoveEffectStacks, protocol-ref), and a new entry goes
        // on with an id of its own.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.global_limit = 1;
        in_place.in_place_limit = 1;
        in_place.count = 1;
        const StatusEffect stagger{"Status_Staggered", 0x7002, "player",
                                   t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(stagger, in_place);
        assert(first.added[0].item == 1 && first.added[0].stacks == 1);
        const auto again = h.hold(stagger, in_place);
        assert(again.ended.size() == 1 && again.ended[0].item == 1);
        assert(again.ended[0].removal_reason == RemovalReason::Removed);
        assert(again.added.size() == 1 && again.added[0].item == 2);
        assert(again.added[0].stacks == 1);
        assert(again.changed.empty() && again.landed() && again.item() == 2);
        assert(h.effects.size() == 1 && h.effects[0].item == 2);
    }
    {
        // `Status_Volatile`: STACK_ExtendDuration at its one stack. What is
        // left plus the extension, from now, never past the maximum, and the
        // stacks and the instigator are not touched.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::ExtendDuration;
        in_place.global_limit = 1;
        in_place.in_place_limit = 1;
        in_place.extended_maximum = 15;
        const StatusEffect bolt{"Status_Volatile", 0x5429e3dbe2310001, "player",
                                t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(bolt, in_place);
        assert(first.added.size() == 1 && first.added[0].stacks == 1);
        // Two seconds in, four left: 4 + Max(6 - 4, 3) = 7.
        const TP two_in = t0 + std::chrono::seconds(2);
        StatusEffect second_bolt = bolt;
        second_bolt.applied = two_in;
        second_bolt.expires = two_in + std::chrono::seconds(6);
        second_bolt.instigator = "other";
        in_place.extension = 3;
        const auto second = h.hold(second_bolt, in_place);
        assert(second.changed.size() == 1 && second.added.empty() && second.ended.empty());
        assert(second.item() == first.item() && second.changed[0].stacks == 1);
        assert(std::fabs(left(second.changed[0], two_in) - 7.0) < 1e-9);
        assert(second.changed[0].applied == two_in);
        assert(second.changed[0].instigator == "player");   // not the new applier
        // The log can tell an extension from a reset: what was added, what was left.
        assert(!first.extended_by && !first.remaining_before);
        assert(second.extended_by && std::fabs(*second.extended_by - 3.0) < 1e-9);
        assert(second.remaining_before && std::fabs(*second.remaining_before - 4.0) < 1e-9);
        // 7 + 3 = 10, 10 + 3 = 13, 13 + 3 = 16 -> 15.
        h.hold(second_bolt, in_place);
        h.hold(second_bolt, in_place);
        h.hold(second_bolt, in_place);
        assert(h.effects.size() == 1);
        assert(std::fabs(left(h.effects[0], two_in) - 15.0) < 1e-9);
        // The entry is the same one throughout, and the sum of the parts
        // held: 15 is the maximum and no more.
        assert(h.effects[0].item == first.item());
        // A negative extension still may not run past what is left by more
        // than it takes, and never past the maximum.
        in_place.extended_maximum = 100;
        in_place.extension = -1;
        const auto shorter = h.hold(second_bolt, in_place);
        assert(std::fabs(left(shorter.changed[0], two_in) - 14.0) < 1e-9);
        // A maximum of nothing at all: what is left is held to it, and the
        // entry's own clock is now.
        in_place.extension = 0;
        in_place.extended_maximum = 0;
        const auto none = h.hold(second_bolt, in_place);
        assert(none.changed.size() == 1 && none.added.empty() && none.ended.empty());
        assert(none.changed[0].expires == two_in);
    }
    for (const auto refresh : {StackRefresh::AlwaysRefresh, StackRefresh::NeverRefresh}) {
        // Only an extension reports what it added and what was left.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = refresh;
        in_place.global_limit = 1;
        in_place.in_place_limit = 1;
        in_place.extension = 3;
        in_place.extended_maximum = 15;
        const StatusEffect bolt{"Status_Volatile", 0x5429e3dbe2310001, "player", t0, t0 + std::chrono::seconds(6)};
        h.hold(bolt, in_place);
        StatusEffect again = bolt;
        again.applied = t0 + std::chrono::seconds(2);
        again.expires = again.applied + std::chrono::seconds(6);
        const auto out = h.hold(again, in_place);
        assert(!out.extended_by && !out.remaining_before);
    }
    {
        // An entry without an end has no length to extend: nothing happens.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::ExtendDuration;
        in_place.global_limit = 1;
        in_place.in_place_limit = 1;
        in_place.extended_maximum = 15;
        in_place.extension = 3;
        const StatusEffect forever{"Status_Sticky", 0x7003, "player", t0, zero};
        const auto first = h.hold(forever, in_place);
        assert(first.added.size() == 1 && first.added[0].item == 1);
        StatusEffect again = forever;
        again.applied = t0 + std::chrono::seconds(1);
        const auto out = h.hold(again, in_place);
        assert(!out.landed() && out.item() == 0);
        assert(out.added.empty() && out.changed.empty() && out.ended.empty());
        assert(h.effects.size() == 1 && h.effects[0].expires == zero);
    }
    {
        // RefreshUntilLimit refreshes only below the limit: at it, neither
        // rule does anything at all.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::RefreshUntilLimit;
        in_place.global_limit = 3;
        in_place.in_place_limit = 3;
        in_place.count = 2;
        const StatusEffect shock{"Status_Shocked", 0x7004, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        const auto first = h.hold(shock, in_place);
        assert(first.added[0].stacks == 2);
        in_place.count = 1;
        StatusEffect later = shock;
        later.applied = t0 + std::chrono::seconds(1);
        later.expires = t0 + std::chrono::seconds(7);
        const auto below = h.hold(later, in_place);
        assert(below.changed.size() == 1 && below.changed[0].stacks == 3);
        assert(below.changed[0].applied == t0 + std::chrono::seconds(1));
        StatusEffect at_limit = later;
        at_limit.applied = t0 + std::chrono::seconds(2);
        at_limit.expires = t0 + std::chrono::seconds(8);
        const auto out = h.hold(at_limit, in_place);
        assert(!out.landed() && out.changed.empty() && out.added.empty() && out.ended.empty());
        assert(h.effects[0].stacks == 3);
        assert(h.effects[0].applied == t0 + std::chrono::seconds(1));
        // And NeverRefresh at the limit is the same refusal.
        in_place.refresh = StackRefresh::NeverRefresh;
        assert(!h.hold(at_limit, in_place).landed());
        assert(h.effects[0].stacks == 3);
    }
    {
        // An in-place limit of zero: the entry is already at it, whatever its
        // stacks, and the refresh rule answers instead.
        EffectHolder h;
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.refresh = StackRefresh::AlwaysRefresh;
        in_place.in_place_limit = 0;
        in_place.count = 1;
        const StatusEffect shock{"Status_Shocked", 0x7005, "player",
                                 t0, t0 + std::chrono::seconds(6)};
        h.hold(shock, in_place);
        assert(h.effects[0].stacks == 1);
        StatusEffect later = shock;
        later.applied = t0 + std::chrono::seconds(1);
        later.expires = t0 + std::chrono::seconds(7);
        const auto out = h.hold(later, in_place);
        assert(out.ended.size() == 1 && out.ended[0].removal_reason == RemovalReason::Removed);
        assert(out.added.size() == 1 && out.added[0].item == 2);
        assert(out.changed.empty() && out.item() == 2 && out.landed());
    }

    // ---- hold(): the same effect matched by name when there is no record ----
    {
        // By record alone, not by effect group, for the match; the group is
        // what counts against the limits.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect named{"Status_Glee", 0, "player", t0, t0 + std::chrono::seconds(6)};
        h.hold(named, separate);
        h.hold(named, separate);
        assert(h.effects.size() == 2);
        // Another record, same name, no record of its own: the same effect.
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.in_place_limit = 10;
        in_place.count = 2;
        StatusEffect same_name{"Status_Glee", 0, "player", t0, t0 + std::chrono::seconds(6)};
        const auto out = h.hold(same_name, in_place);
        // A match by name is a match: the entry there climbs, it does not
        // add a second entry of the same record.
        assert(out.added.empty() && out.ended.empty());
        assert(out.changed.size() == 1 && out.changed[0].stacks == 3);
        assert(out.changed[0].item == 1 && out.landed() && out.item() == 1);
        assert(h.effects.size() == 2 && h.effects[0].stacks == 3);
        // A different name, same record: still the same effect.
        EffectHolder other;
        StackOrder duration;
        duration.rule = StackRule::OverrideDuration;
        const StatusEffect one{"Status_Glee", 0x8001, "player", t0, t0 + std::chrono::seconds(6)};
        other.hold(one, duration);
        StatusEffect renamed{"Status_Glee_Renamed", 0x8001, "player",
                             t0, t0 + std::chrono::seconds(9)};
        const auto swapped = other.hold(renamed, duration);
        assert(swapped.ended.size() == 1 && swapped.added.size() == 1);
        assert(swapped.added[0].name == "Status_Glee_Renamed");
        assert(swapped.added[0].record == 0x8001);
    }
    {
        // A record compares only against its own source when sources are
        // compared (protocol-ref, protocol-ref), and the entry that stands is
        // the first match in the list's own order.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect note{"Status_Glee", 0x8002, "first", t0, t0 + std::chrono::seconds(6)};
        h.hold(note, separate);
        StatusEffect other = note;
        other.instigator = "second";
        h.hold(other, separate);
        assert(h.effects.size() == 2);
        StackOrder in_place;
        in_place.rule = StackRule::StackInPlace;
        in_place.in_place_limit = 10;
        in_place.count = 1;
        in_place.compare_source = true;
        StatusEffect second = note;
        second.instigator = "second";
        const auto out = h.hold(second, in_place);
        assert(out.changed.size() == 1 && out.added.empty() && out.ended.empty());
        assert(out.item() == 2 && out.changed[0].stacks == 2);
        assert(h.effects.size() == 2);
    }

    // ---- reap(): every effect whose time is up, and a corpse's ----
    {
        EffectHolder h;
        StatusEffect timed{"Status_Burning", 0x9001, "player", t0, t0 + std::chrono::seconds(1)};
        StatusEffect passive{"Passive_Relentless", 0x9002, "player",
                             t0, t0 + std::chrono::seconds(60)};
        passive.granted = true;
        StatusEffect forever{"Status_Sticky", 0x9003, "player", t0, zero};
        StatusEffect granted_timed{"Passive_Guard", 0x9004, "player",
                                   t0, t0 + std::chrono::seconds(1)};
        granted_timed.granted = true;
        h.effects.push_back(timed);
        h.effects.push_back(passive);
        h.effects.push_back(forever);
        h.effects.push_back(granted_timed);
        // An end exactly now is up: `expires <= now`.
        const auto up = h.reap(t0 + std::chrono::seconds(1), true);
        assert(up.size() == 2);
        assert(up[0].name == "Status_Burning" && up[1].name == "Passive_Guard");
        // reap() stamps nothing: what it hands back is the entry as it stood.
        assert(up[0].removal_reason == RemovalReason::Expired);
        assert(up[0].applied == t0 && up[0].expires == t0 + std::chrono::seconds(1));
        assert(h.effects.size() == 2);
        assert(h.effects[0].name == "Passive_Relentless");
        assert(h.effects[1].name == "Status_Sticky" && h.effects[1].expires == zero);

        // A death takes everything a skill did not grant, whatever its clock
        // says; a granted passive stands until the skill goes.
        const auto dead = h.reap(t0 + std::chrono::seconds(1), false);
        assert(dead.size() == 1 && dead[0].name == "Status_Sticky");
        assert(h.effects.size() == 1 && h.effects[0].granted);
        assert(h.reap(t0 + std::chrono::seconds(1), false).empty());
        assert(h.effects.size() == 1);
        // On its feet again, it runs its own clock out.
        assert(h.reap(t0 + std::chrono::seconds(59), true).empty());
        assert(h.reap(t0 + std::chrono::seconds(60), true).size() == 1);
        assert(h.effects.empty());
    }
    {
        // A corpse's granted passive is exactly what a death does not take,
        // and everything else it does -- the fix for "A player dies and gets
        // up where they fell".
        EffectHolder h;
        StatusEffect passive{"Passive_Relentless", 0x9005, "player",
                             t0, t0 + std::chrono::seconds(600)};
        passive.granted = true;
        StatusEffect timed{"Status_Burning", 0x9006, "player",
                           t0, t0 + std::chrono::seconds(600)};
        h.effects.push_back(passive);
        h.effects.push_back(timed);
        const auto out = h.reap(t0, false);
        assert(out.size() == 1 && out[0].name == "Status_Burning");
        assert(!out[0].granted);
        assert(h.effects.size() == 1 && h.effects[0].granted);
        // Alive, it stands as long as the skill is held.
        assert(h.reap(t0 + std::chrono::seconds(599), true).empty());
        assert(h.effects.size() == 1);
    }

    // ---- due(): one tick per call per effect, the clock set from now ----
    {
        EffectHolder h;
        StatusEffect ticking{"Status_Conflagrating", 0xa001, "player",
                             t0, t0 + std::chrono::seconds(4)};
        ticking.tick_seconds = 0.5;
        ticking.next_tick = t0;
        StatusEffect still{"Status_Shell", 0xa002, "player", t0, t0 + std::chrono::seconds(4)};
        StatusEffect unscheduled = ticking;
        unscheduled.name = "Status_Unscheduled";
        unscheduled.next_tick = zero;
        StatusEffect negative = ticking;
        negative.name = "Status_Negative";
        negative.tick_seconds = -0.5;
        h.effects.push_back(ticking);
        h.effects.push_back(still);
        h.effects.push_back(unscheduled);
        h.effects.push_back(negative);

        // Zero does not tick, and neither does a negative interval.
        const auto first = h.due(t0);
        assert(first.size() == 1 && first[0].name == "Status_Conflagrating");
        // The copy handed back is pushed before the clock moves, so it
        // carries the previous tick's stamp -- epoch zero, for a first.
        assert(first[0].last_tick == zero);
        assert(first[0].next_tick == t0);
        assert(h.effects[0].last_tick == t0);
        assert(h.effects[0].next_tick == t0 + std::chrono::milliseconds(500));
        assert(h.effects[1].last_tick == zero && h.effects[1].next_tick == zero);
        assert(h.effects[2].last_tick == zero && h.effects[2].next_tick == zero);
        assert(h.effects[3].last_tick == zero && h.effects[3].next_tick == t0);
        // One tick per call at most: the same instant pays nothing more.
        assert(h.due(t0).empty());
        // A clock that has not come round is not due.
        assert(h.due(t0 + std::chrono::milliseconds(499)).empty());
        const auto second = h.due(t0 + std::chrono::milliseconds(500));
        assert(second.size() == 1);
        // The copy again carries the clock as it stood before this tick.
        assert(second[0].last_tick == t0);
        assert(second[0].next_tick == t0 + std::chrono::milliseconds(500));
        assert(h.effects[0].next_tick == t0 + std::chrono::milliseconds(1000));
        // A long stall pays one tick, not a burst, and the next tick is set
        // from now rather than from what it should have been.
        const TP stall = t0 + std::chrono::seconds(10);
        const auto stalled = h.due(stall);
        assert(stalled.size() == 1);
        assert(stalled[0].last_tick == t0 + std::chrono::milliseconds(500));
        assert(h.effects[0].next_tick == stall + std::chrono::milliseconds(500));
        // Nothing an effect never scheduled ever moves.
        assert(h.effects[2].next_tick == zero && h.effects[3].last_tick == zero);
    }
    {
        // Two entries with clocks of their own tick on their own, as
        // `Status_Conflagrating`'s two applications a second apart do.
        EffectHolder h;
        StatusEffect early{"Status_Conflagrating", 0xa003, "player",
                           t0, t0 + std::chrono::seconds(4)};
        early.tick_seconds = 0.5;
        early.next_tick = t0;
        h.effects.push_back(early);
        StatusEffect late = early;
        late.applied = t0 + std::chrono::seconds(1);
        late.expires = t0 + std::chrono::seconds(5);
        late.next_tick = t0 + std::chrono::seconds(1);
        h.effects.push_back(late);
        assert(h.due(t0).size() == 1);
        assert(h.due(t0 + std::chrono::seconds(1)).size() == 2);
        // The sum of the two clocks' steps: each half a second from its own.
        assert(h.effects[0].next_tick == t0 + std::chrono::milliseconds(1500));
        assert(h.effects[1].next_tick == t0 + std::chrono::milliseconds(1500));
    }

    // ---- CompositeEffectWorld: which world an actor belongs to ----
    {
        FakeWorld mobs;
        FakeWorld people;
        mobs.known = {1};
        people.known = {2};
        mobs.health = 100.0f;
        mobs.stat_value = 0.75f;
        people.stat_value = -0.25f;
        CompositeEffectWorld door({&mobs, &people});

        // Each actor is asked of the worlds in turn and belongs to the first
        // that knows it, so the second is never asked for the first's.
        const auto mob = door.view(1);
        assert(mob.has_value());
        assert(mob->health == 100.0f && mob->max_health == 200.0f);
        assert(mob->level == 7 && mob->elite_rank == 0);
        assert(mob->stat_of("MagicalMitigation") == 0.75f);
        assert(mobs.view_calls == 1 && people.view_calls == 0);
        const auto person = door.view(2);
        assert(person.has_value() && person->stat_of("MagicalMitigation") == -0.25f);
        assert(mobs.view_calls == 2 && people.view_calls == 1);
        // An actor no world holds: nothing, and both were asked.
        assert(!door.view(3).has_value());
        assert(mobs.view_calls == 3 && people.view_calls == 2);

        // Standing is the owning world's answer, not anybody else's: the
        // first world that knows the actor has the last word on it.
        mobs.standing = false;
        people.standing = true;
        assert(!door.alive(1));
        assert(door.alive(2));
        assert(!door.alive(3));
        // The default `has` is `view`'s answer, and the door's is any world's.
        assert(door.has(1) && door.has(2) && !door.has(3));
    }
    {
        // A world that says it holds an actor through `has` is asked no view to route alive, move_stat, hold_effect or
        // restore: building one copies the actor's effects and stat tables, per hit and recipient.
        struct Counted : FakeWorld {
            mutable int has_calls = 0;
            bool has(uint64_t actor) const override { ++has_calls; return holds(actor); }
        };
        Counted mobs, people;
        mobs.known = {1};
        people.known = {2};
        CompositeEffectWorld door({&mobs, &people});
        assert(door.alive(2) && !door.alive(3));
        door.move_stat(2, "Health", 1.0f, std::nullopt, std::nullopt);
        door.restore(2, 1.0f);
        assert(door.hold_effect(2, StatusEffect{"Status_C", 0xb006, "player", t0, t0 + std::chrono::seconds(4)}).landed());
        assert(mobs.view_calls == 0 && people.view_calls == 0);
        assert(people.move_calls == 1 && people.restore_calls == 1 && people.hold_calls == 1);
        assert(mobs.move_calls == 0 && mobs.restore_calls == 0 && mobs.hold_calls == 0);
        assert(mobs.has_calls == 5 && people.has_calls == 5);   // 3 is asked of both, and found in neither
    }
    {
        FakeWorld mobs;
        FakeWorld people;
        mobs.known = {1};
        people.known = {2};
        mobs.move_result = 42.5f;
        people.move_result = -7.0f;
        people.restore_result = 3.5f;
        CompositeEffectWorld door({&mobs, &people});

        assert(door.move_stat(1, "MagicalMitigation", -0.15f, std::nullopt, std::nullopt) == 42.5f);
        assert(mobs.move_calls == 1 && mobs.last_actor == 1);
        assert(mobs.move_by == -0.15f);
        assert(people.move_calls == 0);
        assert(door.move_stat(2, "Health", 1.0f, std::nullopt, 10.0f) == -7.0f);
        assert(people.move_calls == 1 && people.last_actor == 2);
        assert(people.move_by == 1.0f);
        assert(mobs.move_calls == 1);
        // An actor no world holds moves nothing and is asked of nobody.
        assert(door.move_stat(3, "Health", 1.0f, std::nullopt, std::nullopt) == 0.0f);
        assert(mobs.move_calls == 1 && people.move_calls == 1);

        assert(door.restore(2, 40.0f) == 3.5f);
        assert(people.restore_calls == 1 && people.restore_amount == 40.0f);
        assert(mobs.restore_calls == 0);
        assert(door.restore(3, 40.0f) == 0.0f);
        assert(people.restore_calls == 1);
    }
    {
        FakeWorld mobs;
        FakeWorld people;
        mobs.known = {1};
        people.known = {2};
        CompositeEffectWorld door({&mobs, &people});
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        const StatusEffect burn{"Status_Burning", 0xb001, "player",
                                t0, t0 + std::chrono::seconds(4)};
        const auto held = door.hold_effect(1, burn, separate);
        assert(held.added.size() == 1 && held.added[0].item == 1);
        assert(mobs.hold_calls == 1 && mobs.last_actor == 1);
        assert(people.hold_calls == 0);
        assert(mobs.holder.effects.size() == 1 && people.holder.effects.empty());
        // An actor no world holds: a refusal, and no id handed out anywhere.
        const auto lost = door.hold_effect(3, burn, separate);
        assert(!lost.landed() && lost.item() == 0);
        assert(lost.added.empty() && lost.changed.empty() && lost.ended.empty());
        assert(mobs.hold_calls == 1 && people.hold_calls == 0);
        assert(mobs.holder.next_item == 1 && people.holder.next_item == 0);
    }
    {
        // The clocks are everyone's: both worlds' expiries come back through
        // the one door, each world's own first.
        FakeWorld a;
        FakeWorld b;
        a.known = {1};
        b.known = {2};
        a.id = 1;
        b.id = 2;
        a.holder.effects.push_back(
            StatusEffect{"Status_A", 0xb002, "player", t0, t0 + std::chrono::seconds(1)});
        b.holder.effects.push_back(
            StatusEffect{"Status_B", 0xb003, "player", t0, t0 + std::chrono::seconds(1)});
        CompositeEffectWorld door({&a, &b});
        const auto gone = door.expired(t0 + std::chrono::seconds(1));
        assert(gone.size() == 2);
        assert(gone[0].first == 1 && gone[0].second.name == "Status_A");
        assert(gone[1].first == 2 && gone[1].second.name == "Status_B");
        assert(a.holder.effects.empty() && b.holder.effects.empty());
        assert(door.expired(t0 + std::chrono::seconds(1)).empty());
    }
    {
        FakeWorld a;
        FakeWorld b;
        a.known = {1};
        b.known = {2};
        a.id = 1;
        b.id = 2;
        StatusEffect tick_a{"Status_A", 0xb004, "player", t0, t0 + std::chrono::seconds(4)};
        tick_a.tick_seconds = 0.5;
        tick_a.next_tick = t0;
        StatusEffect tick_b = tick_a;
        tick_b.name = "Status_B";
        a.holder.effects.push_back(tick_a);
        b.holder.effects.push_back(tick_b);
        CompositeEffectWorld door({&a, &b});
        const auto ticks = door.due_ticks(t0);
        assert(ticks.size() == 2);
        assert(ticks[0].first == 1 && ticks[0].second.name == "Status_A");
        assert(ticks[1].first == 2 && ticks[1].second.name == "Status_B");
        assert(ticks[0].second.last_tick == zero);
        // Both clocks moved, so nothing is due at that same instant again.
        assert(door.due_ticks(t0).empty());
        assert(a.holder.effects[0].last_tick == t0);
        assert(b.holder.effects[0].last_tick == t0);
    }
    {
        // A door with nothing behind it refuses every actor.
        CompositeEffectWorld door({});
        assert(!door.view(1).has_value());
        assert(!door.alive(1));
        assert(door.move_stat(1, "Health", 1.0f, std::nullopt, std::nullopt) == 0.0f);
        assert(door.restore(1, 10.0f) == 0.0f);
        const StatusEffect burn{"Status_Burning", 0xb005, "player",
                                t0, t0 + std::chrono::seconds(1)};
        assert(!door.hold_effect(1, burn).landed());
        assert(door.expired(t0).empty());
        assert(door.due_ticks(t0).empty());
    }
    {
        // `bPersistsThroughDeath` on a corpse (`EffectHolder::reap`,
        // `UAoCStatsComponent::OnDeathInternal` at protocol-ref): when `alive`
        // is false, non-persisting effects are reaped, while effects with
        // `persists_through_death` stay until their own clock runs out.
        EffectHolder h;
        StackOrder separate;
        separate.rule = StackRule::StackSeparate;
        StatusEffect food{"Consumable_Food_AlchemistsAppleTart", 0x5429e6f6a8c101ecULL,
                          "player", t0, t0 + std::chrono::seconds(3600)};
        StatusEffect scroll{"Consumable_Scroll_AdventureXP_T1", 0x5429e6f6cb200250ULL,
                            "player", t0, t0 + std::chrono::seconds(10800)};
        scroll.persists_through_death = true;
        assert(h.hold(food, separate).landed());
        assert(h.hold(scroll, separate).landed());
        const auto on_death = h.reap(t0 + std::chrono::seconds(10), false);
        assert(on_death.size() == 1 && on_death[0].name == food.name);
        assert(h.effects.size() == 1 && h.effects[0].name == scroll.name);
        // The same rule names what a death leaves standing, for the icons too
        // (`GameServer::drop_buff_icons_on_death`).
        StatusEffect passive{"Passive_Relentless", 0x9007, "player", t0, t0 + std::chrono::seconds(600)};
        passive.granted = true;
        assert(scroll.survives_death() && passive.survives_death() && !food.survives_death());
        // Once its own clock expires, even a persisting effect is reaped.
        const auto at_end = h.reap(t0 + std::chrono::seconds(10800), false);
        assert(at_end.size() == 1 && at_end[0].name == scroll.name && h.effects.empty());
    }

    std::cout << "status effects: 5 stacking rules, expiry, ticks, composite door\n";
    return 0;
}
