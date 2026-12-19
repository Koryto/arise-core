// #1210: each Nimble Dance tick takes one debuff stack off, or one crowd
// control when the target is held by one. The client's CacheDB
// (FAbilityHitRecord, client type layout) gives
// Bard_Dance_Nimble_Dispel_Debuff MaxNumEffectsToRemove 1, filter
// "IsDebuff(GetEffect())", and Bard_Dance_Nimble_Dispel_CC 1,
// "EffectHasTag(GetEffect(), \"CrowdControlConstraint\")"; the LingerTick
// recurses into both, each behind its own requirement. The export had lost
// both removals (restored by design generator).
#include "abilities/effect_record_catalog.h"
#include "abilities/notify_hits.h"
#include "abilities/skill_tree_catalog.h"
#include "net/effect_engine.h"
#include "stats/stat_design_data.h"
#include "world/npc_combat.h"

#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>

namespace {

constexpr uint64_t kBardActor = 0x1000001;

struct Sink final : aoc::net::IEffectSink {
    aoc::world::CharacterSnapshot bard;
    std::optional<aoc::world::CharacterSnapshot> caster(const std::string& key) override {
        return key == "bard" ? std::optional(bard) : std::nullopt;
    }
    uint64_t actor_of(const std::string& key) override { return key == "bard" ? kBardActor : 0; }
    void effect_shown(uint64_t, const aoc::world::NpcEffect&, double) override {}
    void effect_hidden(uint64_t, const aoc::world::NpcEffect&) override {}
    void effect_dealt(const std::string&, uint64_t, const std::vector<aoc::net::EffectDamage>&, uint64_t,
                      uint64_t) override {}
    void effect_restored(const std::string&, uint64_t, const aoc::net::EffectDamage&, float, uint64_t) override {}
};

int stacks_of(const aoc::net::EffectEngine& engine, uint64_t effect) {
    const auto held = engine.standing_effect(kBardActor, effect);
    return held ? held->stacks : 0;
}

}  // namespace

int main() {
    const auto docs = (std::filesystem::path(AOC_REPO_ROOT) / "design").string();
    const auto design = aoc::stats::StatDesignData::load({docs + "/stat-definitions.json",
                                                          docs + "/stat-initializers.json",
                                                          docs + "/stat-equations.json",
                                                          docs + "/stat-curves.json",
                                                          docs + "/stat-formulas.json"});
    const auto records = aoc::abilities::EffectRecordCatalog::load(docs + "/effect-records.json");
    const auto skills = aoc::abilities::SkillTreeCatalog::load(docs + "/skill-trees.json");

    // The records, as the client's CacheDB has them.
    const auto* tick = records.hit("Bard_Dance_Nimble_LingerTick");
    const auto* debuff = records.hit("Bard_Dance_Nimble_Dispel_Debuff");
    const auto* control = records.hit("Bard_Dance_Nimble_Dispel_CC");
    assert(tick && debuff && control && tick->recursive.size() == 2);
    assert(tick->recursive[0].hit_id == debuff->id && tick->recursive[1].hit_id == control->id);
    assert(debuff->removes.empty() && debuff->max_removed == 1 && debuff->removal_filter == "IsDebuff(GetEffect())");
    assert(control->removes.empty() && control->max_removed == 1
           && control->removal_filter == "EffectHasTag(GetEffect(), \"CrowdControlConstraint\")");
    // #2017: both Default_Recursive dispel gates must land on every Nimble Dance tick (not once per cast).
    assert(aoc::abilities::lands_per_parent_landing(*debuff, "Default_Recursive"));
    assert(aoc::abilities::lands_per_parent_landing(*control, "Default_Recursive"));

    const auto* poison = records.find("Status_Poisoned");
    const auto* nimble = records.find("Bard_Dance_Nimble");
    const auto* stun = records.find("General_Stun");
    assert(poison && nimble && stun);

    aoc::world::NpcCombatWorld world;
    aoc::world::NpcPlacement placement;
    placement.id = "bard"; placement.health = 1000; placement.level = 25;
    world.add(placement, kBardActor);
    Sink sink;
    sink.bard.identity = {"bard", "world", "bard", "Bard", 0, 25};
    sink.bard.health = {1000.0f, 1000.0f};
    aoc::net::EffectEngine engine(records, skills, world, sink);
    engine.set_stat_design(&design);
    const auto now = aoc::world::EffectClock::now();

    // Five poison stacks and the dance's own buff: each tick's debuff
    // dispel takes one poison stack and leaves the buff.
    engine.apply_hit("bard", "Mycellion_SporeExplosion_Hit", kBardActor, now);
    engine.apply_hit("bard", "Bard_Dance_Nimble_LingerTick", kBardActor, now);
    assert(stacks_of(engine, poison->id) == 5 && engine.holds(kBardActor, nimble->id));
    for (int left = 4; left >= 0; --left) {
        engine.apply_hit("bard", "Bard_Dance_Nimble_Dispel_Debuff", kBardActor, now);
        assert(stacks_of(engine, poison->id) == left);
        assert(engine.holds(kBardActor, nimble->id));
    }
    assert(!engine.holds(kBardActor, poison->id));
    std::cout << "  [ok] a Nimble tick takes one poison stack off, the buff stays\n";

    // Held by a crowd control, the debuff dispel's requirement refuses and
    // the CC dispel takes the stun instead; the poison waits for the next tick.
    engine.apply_hit("bard", "Mycellion_SporeExplosion_Hit", kBardActor, now);
    aoc::world::StatusEffect held{stun->name, stun->id, "enemy", now, now + std::chrono::seconds(5)};
    held.category = stun->category;
    held.tags = stun->tags;
    const bool landed = world.hold_effect(kBardActor, held).landed();
    assert(landed);
    engine.apply_hit("bard", "Bard_Dance_Nimble_Dispel_Debuff", kBardActor, now);
    assert(stacks_of(engine, poison->id) == 5 && engine.holds(kBardActor, stun->id));
    engine.apply_hit("bard", "Bard_Dance_Nimble_Dispel_CC", kBardActor, now);
    assert(!engine.holds(kBardActor, stun->id) && stacks_of(engine, poison->id) == 5);
    // With the stun gone the CC dispel's requirement refuses in turn.
    engine.apply_hit("bard", "Bard_Dance_Nimble_Dispel_CC", kBardActor, now);
    assert(stacks_of(engine, poison->id) == 5);
    engine.apply_hit("bard", "Bard_Dance_Nimble_Dispel_Debuff", kBardActor, now);
    assert(stacks_of(engine, poison->id) == 4);
    std::cout << "  [ok] under a stun the tick takes the stun, not the poison\n";
    return 0;
}
