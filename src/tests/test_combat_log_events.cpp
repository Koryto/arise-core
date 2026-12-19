// The combat jsonl's events built from plain facts (net/combat_log_events.h).
#include "net/combat_log_events.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <iostream>

using namespace aoc::net;
using json = nlohmann::json;

namespace {
json parsed(const CombatEvent& event) { return json::parse(combat_json(event)); }
}  // namespace

int main() {
    // An effect on/off becomes apply/expire on the bearer, put there by `from`; the ability is the source.
    {
        ActorEvent on;
        on.actor = "gm-8";
        on.kind = "effect_on";
        on.from = "Muffz";
        on.ability = "WeaponCombo_Daggers_DW";
        on.effect = "Status_Bleed";
        on.stacks = 2;
        on.seconds = 5.0;
        const auto line = effect_event(on);
        assert(line.ev == "effect_apply" && line.actor == "Muffz" && line.target == "gm-8");
        assert(line.source_ability == "WeaponCombo_Daggers_DW" && line.ability.empty());
        assert(line.stacks == 2 && line.duration == 5.0);

        assert(!line.extended_by && !line.remaining_before);
        assert(!parsed(line).contains("extended_by") && !parsed(line).contains("remaining_before"));

        // An extension of a standing entry carries what was added and what was left; duration stays the total.
        on.extended_by = 7.86;
        on.remaining_before = 0.14;
        on.seconds = 8.0;
        const auto ext = parsed(effect_event(on));
        assert(ext["extended_by"] == 7.86 && ext["remaining_before"] == 0.14 && ext["duration"] == 8.0);
        on.extended_by.reset();
        on.remaining_before.reset();
        on.seconds = 5.0;

        on.kind = "effect_off";
        assert(effect_event(on).ev == "effect_expire");

        on.kind = "damage";
        on.value = 12.0;
        const auto recv = effect_event(on);
        assert(recv.ev == "effect_recv" && recv.kind == "damage" && recv.value == 12.0);

        on.kind = "mana";
        on.value = 144.0;
        const auto mana_recv = effect_event(on);
        assert(mana_recv.ev == "effect_recv" && mana_recv.kind == "mana" && mana_recv.value == 144.0);

        on.kind = "cast";
        assert(effect_event(on).ev.empty());
    }

    // A cast carries the combo expectation and what it cost.
    {
        CastFacts cast;
        cast.use = 231;
        cast.client_key = "bot:1";
        cast.actor = "Muffz";
        cast.weapon = "Daggers";
        cast.ability = "WeaponCombo_Daggers_DW";
        cast.combo_step = 3;
        cast.chain_press = 3;
        cast.expect_finisher_press = 6;
        cast.expect_extended_press = 7;
        cast.cost = "10 Stamina";
        const auto j = parsed(cast_event(cast));
        assert(j["ev"] == "cast" && j["use"] == 231 && !j.contains("cast_id") && j["actor_id"] == "bot:1");
        assert(j["chain_press"] == 3 && j["expect_finisher_press"] == 6 && j["expect_extended_press"] == 7);
        assert(j["reason"] == "10 Stamina");
    }

    // A refusal joins the detail to the reason; a miss and a purchase are one line each.
    {
        RefuseFacts refuse;
        refuse.use = 9;
        refuse.who = "Muffz";
        refuse.ability = "Fireball";
        refuse.reason = "on cooldown";
        refuse.detail = "71.2s";
        assert(refuse_event(refuse).reason == "on cooldown: 71.2s");
        refuse.detail.clear();
        assert(refuse_event(refuse).reason == "on cooldown");
        assert(refuse_event(refuse).use == 9);
        refuse.use.reset();
        assert(!refuse_event(refuse).use);

        const auto miss = miss_event("bot:1", 4, "Fireball", "gm-2", "out of reach");
        assert(miss.ev == "miss" && miss.use == 4 && miss.actor_id == "bot:1" && miss.target_id == "gm-2"
               && miss.reason == "out of reach");

        assert(points_event("k", "Muffz", "Sword_Swiftness", true).reason == "bought");
        assert(points_event("k", "Muffz", "Sword_Swiftness", false).reason == "refunded");
    }

    // Only a refusal of !skill is a points line.
    assert(is_points_refusal("Not enough Combat_Weapon points"));
    assert(is_points_refusal("No single skill matches 'x'"));
    assert(is_points_refusal("Foo is not owned"));
    assert(is_points_refusal("Foo is one of a choice"));
    assert(!is_points_refusal("Muffz owns 3 skills"));
    assert(points_refusal_event("k", "Muffz", "Not enough x").reason == "Not enough x");

    // A hit: the finisher marks come from the record's tags, `expected` skips effects with a
    // requirement, `missing` is what is listed and stands on nobody, and nothing is missing when `after` is empty.
    {
        aoc::abilities::EffectHit record;
        record.tags = {"ComboStep.End", "ComboStep.End2"};
        record.effects.resize(3);
        record.effects[0].effect = "Status_Wounded";
        record.effects[1].effect = "Status_Bleed";
        record.effects[2].effect = "Status_Rare";
        record.effects[2].requirement = "Crit";
        HitTrace trace;
        trace.use = 231;
        trace.key = 2;
        trace.hit = "WeaponCombo_Daggers_DW_Hit6";
        trace.target = "gm-8";
        trace.damage = 21;
        trace.added = {"Status_Wounded"};
        const std::vector<std::string> after{"Status_Wounded"};
        HitFacts facts{trace, "bot:1", "WeaponCombo_Daggers_DW", 6, &record, after, DamageInputs{0.5, 42.0, 1.0, 1.0, 21}};
        const auto j = parsed(hit_event(facts));
        assert(j["ev"] == "hit" && j["use"] == 231 && j["actor_id"] == "bot:1" && j["combo_step"] == 6);
        assert(j["is_finisher"] == true && j["is_extended_finisher"] == true);
        assert(j["expected"] == json::array({"Status_Wounded", "Status_Bleed"}));
        assert(j["missing"] == json::array({"Status_Bleed"}));
        assert(j["dmg"] == 21 && j["inputs"]["power"] == 42.0);

        const std::vector<std::string> unknown;
        HitFacts died{trace, "bot:1", {}, std::nullopt, &record, unknown, std::nullopt};
        const auto d = hit_event(died);
        assert(d.missing.empty() && !d.inputs && !d.combo_step && d.ability.empty());

        trace.field = "Fire";
        trace.use = 0;
        HitFacts field{trace, {}, {}, std::nullopt, nullptr, after, std::nullopt};
        const auto f = hit_event(field);
        assert(f.reason == "field:Fire" && !f.use && f.actor_id.empty() && !f.is_finisher);
    }

    std::cout << "test_combat_log_events: ok\n";
    return 0;
}
