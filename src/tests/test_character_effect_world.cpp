// The adapter between the effect engine's actor ids and the characters behind
// WorldState's lock: which actor is which character, what one bound actor reads
// (pools, level, the moved stats, the alignments), and what every call answers
// for an actor this world does not hold.
#include "net/character/character_effect_world.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

// The characters the fixture world holds, keyed by id.
//
// `WorldState`'s own bodies live in net/world_state/world_state.cpp, and this
// test does not link the storage implementation of WorldState.
// The `WorldState` members `CharacterEffectWorld` calls are therefore
// defined below against this store, each mirroring the rule of the one it
// stands in for (world/character.h, world/status_effects.cpp) and citing it.
//
// `heal_calls` counts the heals the fixture was actually asked for, so that a
// module that reports "nothing restored" and a module that never reached the
// character at all -- `restore`'s three early returns, character_effect_world
// .h:125-127 -- can be told apart by more than the value they both answer 0.
struct Slot {
    aoc::world::CharacterSnapshot snapshot;
    aoc::world::StackOrder last_order;   // the order the last hold was handed
    uint32_t next_item = 0;              // the last entry id handed out
    int heal_calls = 0;                  // how many times heal() was reached
};

std::map<std::string, Slot>& store() {
    static std::map<std::string, Slot> slots;
    return slots;
}

using Clock = std::chrono::steady_clock;
using Half = std::chrono::duration<double>;

/// A fixed point on the steady clock, exactly: every fraction below is a whole
/// number of 100 ns ticks, so the answer does not depend on the clock's period.
Clock::time_point at(double seconds) {
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(Half(seconds)));
}

/// The one character this fixture logs in: a level-one Rogue, every pool full
/// (world/character.h:294, `fill_pools`) at 113 health, 90 mana, 100 stamina.
Slot rogue() {
    Slot slot;
    slot.snapshot.identity =
        aoc::world::CharacterIdentity{"rogue", "world", "TestRogue", "Rogue", 0, 1};
    slot.snapshot.health = {113.0f, 113.0f};
    slot.snapshot.mana = {90.0f, 90.0f};
    slot.snapshot.stamina = {100.0f, 100.0f};
    return slot;
}

/// A second character, level seven: its own pools, level and effect list, so
/// that a call over two bindings has two answers to give.
Slot scout() {
    Slot slot;
    slot.snapshot.identity =
        aoc::world::CharacterIdentity{"scout", "world", "TestScout", "Ranger", 0, 7};
    slot.snapshot.health = {400.0f, 400.0f};
    slot.snapshot.mana = {200.0f, 200.0f};
    slot.snapshot.stamina = {100.0f, 100.0f};
    return slot;
}

void reset() {
    store().clear();
    store().emplace("rogue", rogue());
    store().emplace("scout", scout());
}

aoc::world::StatusEffect effect_named(const char* name, Clock::time_point expires) {
    aoc::world::StatusEffect effect;
    effect.name = name;
    effect.expires = expires;
    return effect;
}

/// The repository the fixture `WorldState` is built over. Nothing reads it:
/// the members defined below answer out of `store()`.
struct Repository final : aoc::net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return std::nullopt; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<aoc::world::CharacterIdentity> find(const std::string&) const override {
        return std::nullopt;
    }
};

}  // namespace

namespace aoc::net::world_state {

// `WorldState::find` (world_state.cpp:34): the character's own snapshot, or
// nothing for an id no session holds.
std::optional<world::CharacterSnapshot> WorldState::find(const std::string& character_id) const {
    const auto it = store().find(character_id);
    return it == store().end() ? std::nullopt
                                : std::optional<world::CharacterSnapshot>(it->second.snapshot);
}

// `WorldState::living` (world_state.cpp): a session holds the id and the character is not dead.
bool WorldState::living(const std::string& character_id) const {
    const auto it = store().find(character_id);
    return it != store().end() && !it->second.snapshot.dead;
}

// `WorldState::dead`: the death flag, nothing for an id no session holds.
std::optional<bool> WorldState::dead(const std::string& character_id) const {
    const auto it = store().find(character_id);
    return it == store().end() ? std::nullopt : std::optional<bool>(it->second.snapshot.dead);
}

// `WorldState::effect_target`: what `view` is built from, taken off the character's own snapshot -- the status
// effects first, then the ability path's not already among them by record (`Character::standing_effects`).
std::optional<WorldState::EffectTarget> WorldState::effect_target(const std::string& character_id) const {
    const auto it = store().find(character_id);
    if (it == store().end()) return std::nullopt;
    const auto& snapshot = it->second.snapshot;
    EffectTarget out;
    out.health = snapshot.health;
    out.mana = snapshot.mana;
    out.stamina = snapshot.stamina;
    out.level = snapshot.identity.level;
    out.class_name = snapshot.identity.class_name;
    out.effects = snapshot.status_effects;
    for (const auto& running : snapshot.ability_effects) {
        out.sheet_held.push_back(running.record);
        if (std::none_of(out.effects.begin(), out.effects.end(),
                         [&](const auto& held) { return held.record == running.record; }))
            out.effects.push_back(running);
    }
    out.sheet_stats = snapshot.sheet_stats;
    out.effect_stats = snapshot.effect_stats;
    return out;
}

// `WorldState::heal` (world_state.cpp:185) over `Character::heal`
// (world/character.h:954) and `VitalPool::restore` (world/character.h:254): up
// to the maximum, and nothing at all for a corpse. The call is counted before
// the corpse is looked at, so "reached and did nothing" reads differently from
// "never reached".
bool WorldState::heal(const std::string& character_id, float amount) {
    const auto it = store().find(character_id);
    if (it == store().end()) return false;
    ++it->second.heal_calls;
    auto& health = it->second.snapshot.health;
    if (it->second.snapshot.dead) return true;
    health.current = std::min(health.maximum, health.current + amount);
    return true;
}

float WorldState::heal_effect(const std::string& character_id, float amount) {
    if (!(amount > 0.0f)) return 0.0f;
    const auto it = store().find(character_id);
    if (it == store().end() || it->second.snapshot.dead) return 0.0f;
    ++it->second.heal_calls;
    auto& health = it->second.snapshot.health;
    const float before = health.current;
    it->second.snapshot.health_history.record(amount, aoc::world::EffectClock::now());
    health.current = std::min(health.maximum, health.current + amount);
    return health.current - before;
}

bool WorldState::record_health_hit(const std::string& character_id, float delta,
                                   std::chrono::steady_clock::time_point now) {
    const auto it = store().find(character_id);
    if (it == store().end()) return false;
    it->second.snapshot.health_history.record(delta, now);
    return true;
}

// `WorldState::move_effect_stat` (world_state.cpp:212) over
// `Character::move_effect_stat` (world/character.h:429): additive, floored at
// zero or at `low`, capped at `high`, and nothing at all for an empty name.
float WorldState::move_effect_stat(const std::string& character_id, const std::string& stat,
                                   float by, std::optional<float> low,
                                   std::optional<float> high) {
    const auto it = store().find(character_id);
    if (it == store().end() || stat.empty()) return 0.0f;
    auto& value = it->second.snapshot.effect_stats[stat];
    value += by;
    value = std::max(low.value_or(0.0f), value);
    if (high) value = std::min(*high, value);
    return value;
}

// `WorldState::hold_status` (world_state.cpp:196) over
// `Character::hold_status` (world/character.h:391). The stacking rules of
// `EffectHolder::hold` are another module's and are not modelled here: what
// this stands in for is the landing of one entry under a fresh item id, the
// record of the order it was given, and the refusal for a corpse.
world::HoldResult WorldState::hold_status(const std::string& character_id, world::StatusEffect effect,
                                          const world::StackOrder& order) {
    world::HoldResult result;
    const auto it = store().find(character_id);
    if (it == store().end()) return result;
    auto& slot = it->second;
    slot.last_order = order;
    if (slot.snapshot.dead) return result;
    effect.item = ++slot.next_item;
    slot.snapshot.status_effects.push_back(effect);
    result.added.push_back(effect);
    return result;
}

// `WorldState::reap_status` (world_state.cpp:202) over `EffectHolder::reap`
// (world/status_effects.cpp:213): everything whose own clock has run out, and
// on a corpse everything but a granted passive.
std::vector<world::StatusEffect> WorldState::reap_status(
    const std::string& character_id, std::chrono::steady_clock::time_point now) {
    std::vector<world::StatusEffect> out;
    const auto it = store().find(character_id);
    if (it == store().end()) return out;
    auto& slot = it->second;
    const bool standing = !slot.snapshot.dead;
    auto kept = slot.snapshot.status_effects.begin();
    for (const auto& effect : slot.snapshot.status_effects) {
        const bool over = effect.expires.time_since_epoch().count() && effect.expires <= now;
        if (over || (!standing && !effect.granted && !effect.persists_through_death)) out.push_back(effect);
        else *kept++ = effect;
    }
    slot.snapshot.status_effects.erase(kept, slot.snapshot.status_effects.end());
    return out;
}

// `WorldState::take` and `WorldState::restore` (world_state.cpp:244, :249) over
// `Character::take` and `Character::restore` (world/character.h): the named
// pool moves down to zero or up to its maximum, and what it really moved comes
// back. `CharacterEffectWorld::move_stat` sends Mana and Stamina here.
static world::VitalSnapshot& pool_of(Slot& slot, world::Vital vital) {
    return vital == world::Vital::Health ? slot.snapshot.health
         : vital == world::Vital::Mana   ? slot.snapshot.mana
                                         : slot.snapshot.stamina;
}

float WorldState::take(const std::string& character_id, world::Vital vital, float amount) {
    const auto it = store().find(character_id);
    if (it == store().end()) return 0.0f;
    auto& pool = pool_of(it->second, vital);
    const float taken = std::min(pool.current, amount);
    pool.current -= taken;
    return taken;
}

float WorldState::restore(const std::string& character_id, world::Vital vital, float amount) {
    const auto it = store().find(character_id);
    if (it == store().end()) return 0.0f;
    auto& pool = pool_of(it->second, vital);
    const float given = std::min(pool.maximum - pool.current, amount);
    pool.current += given;
    return given;
}

// `WorldState::has_effect` and `WorldState::remove_effect` (world_state.cpp:136,
// :142) over the ability path's own effect list (`Character::has_effect`,
// `remove_effect`), which `CharacterEffectWorld::hold_status` asks when a
// removal comes in for an effect the ability path put on (playtest ae69bf64,
// kept by the develop sync of 2026-10-01). This stand-in's characters hold
// nothing on that list -- every effect here goes through `hold_status`
// above -- so neither ever finds one.
bool WorldState::has_effect(const std::string&, uint64_t) { return false; }
bool WorldState::remove_effect(const std::string&, uint64_t) { return false; }

// `WorldState::due_status` (world_state.cpp:207) over `EffectHolder::due`
// (world/status_effects.cpp:225): one tick per effect at most, the clock set
// from now rather than from what it should have been, and nothing for a
// corpse (world/character.h:417).
std::vector<world::StatusEffect> WorldState::due_status(
    const std::string& character_id, std::chrono::steady_clock::time_point now) {
    std::vector<world::StatusEffect> out;
    const auto it = store().find(character_id);
    if (it == store().end() || it->second.snapshot.dead) return out;
    for (auto& effect : it->second.snapshot.status_effects) {
        if (!(effect.tick_seconds > 0)) continue;
        if (!effect.next_tick.time_since_epoch().count() || effect.next_tick > now) continue;
        out.push_back(effect);
        effect.last_tick = now;
        effect.next_tick = now + std::chrono::duration_cast<Clock::duration>(
                                       Half(effect.tick_seconds));
    }
    return out;
}

std::vector<std::pair<uint64_t, world::StatusEffect>> WorldState::reap_status_batch(
    const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, world::StatusEffect>> out;
    for (const auto& [actor, id] : actors)
        for (auto& effect : reap_status(id, now)) out.emplace_back(actor, std::move(effect));
    return out;
}

std::vector<std::pair<uint64_t, world::StatusEffect>> WorldState::due_status_batch(
    const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, world::StatusEffect>> out;
    for (const auto& [actor, id] : actors)
        for (auto& effect : due_status(id, now)) out.emplace_back(actor, std::move(effect));
    return out;
}

}  // namespace aoc::net::world_state

int main() {
    Repository repository;
    aoc::net::world_state::WorldState characters(repository);
    aoc::net::CharacterEffectWorld world(characters);
    reset();

    // ── bind: one actor per character id, the newest binding winning ──────
    //
    // `bind` (character_effect_world.h:46) first unbinds the character id it
    // is given, so a character that comes back under a new actor id cannot be
    // claimed by two actors at once, and then writes actor -> id.
    world.bind(1, "rogue");
    assert(world.character_of(1).has_value() && *world.character_of(1) == "rogue");
    assert(world.actor_of("rogue").has_value() && *world.actor_of("rogue") == 1);

    world.bind(2, "rogue");   // the same character under a second actor
    assert(world.character_of(1) == std::nullopt);   // the old actor is gone
    assert(world.character_of(2).has_value() && *world.character_of(2) == "rogue");
    assert(world.actor_of("rogue").has_value() && *world.actor_of("rogue") == 2);

    world.bind(3, "scout");
    assert(world.character_of(3).has_value() && *world.character_of(3) == "scout");
    assert(world.actor_of("scout").has_value() && *world.actor_of("scout") == 3);
    // Two characters bound: each names its own actor, not the first entry.
    assert(*world.actor_of("rogue") == 2);
    assert(*world.actor_of("scout") == 3);
    // The other direction, with an actor either side of the one that is bound.
    assert(world.character_of(2).has_value() && *world.character_of(2) == "rogue");
    assert(world.character_of(9999) == std::nullopt);
    assert(world.actor_of("nobody") == std::nullopt);

    // `unbind_character` (:51) takes every entry of that id and no other.
    world.unbind_character("rogue");
    assert(world.character_of(2) == std::nullopt);
    assert(world.actor_of("rogue") == std::nullopt);
    assert(world.character_of(3).has_value() && *world.character_of(3) == "scout");
    assert(*world.actor_of("scout") == 3);
    // An id nothing is bound under unbinds nothing.
    world.unbind_character("rogue");
    assert(*world.character_of(3) == "scout");
    assert(world.character_of(2) == std::nullopt);

    // An empty id is an id: nothing refuses it, and it reads back as one.
    world.bind(4, "");
    assert(world.character_of(4).has_value() && world.character_of(4)->empty());
    assert(world.actor_of("").has_value() && *world.actor_of("") == 4);

    // `unbind` (:50) erases by actor, and only by actor.
    world.unbind(4);
    assert(world.character_of(4) == std::nullopt);
    assert(world.actor_of("") == std::nullopt);
    world.unbind(4);   // again, on nothing
    assert(*world.character_of(3) == "scout");
    world.unbind(9999);   // an actor this world never held
    assert(*world.character_of(3) == "scout");

    // Ids and actors that were never bound at all.
    assert(world.character_of(0) == std::nullopt);
    assert(world.character_of(5) == std::nullopt);
    assert(world.actor_of("rogue") == std::nullopt);
    assert(world.actor_of("nobody") == std::nullopt);
    assert(world.actor_of("rog") == std::nullopt);   // a prefix is not the id

    // ── view: what one bound actor reads ──────────────────────────────────
    world.bind(11, "rogue");
    const auto v = world.view(11);
    assert(v.has_value());
    assert(v->health == 113.0f);
    assert(v->max_health == 113.0f);
    assert(v->level == 1);
    assert(v->elite_rank == 0);          // a character has no star rating
    assert(v->default_outgoing == 0);    // the world sets no relationship
    assert(v->effects.empty());
    assert(v->stat_of("Mana") == 90.0f);
    assert(v->stat("Mana") == 90.0f);
    assert(v->stat("Stamina") == 100.0f);
    assert(v->stat("Health") == 0.0f);   // health comes through out.health
    assert(v->stat("Nothing") == 0.0f);  // no design, nothing moved
    assert(v->stat("") == 0.0f);
    // Nothing is aligned until the world has been told otherwise.
    assert(!v->alignments.has_value());

    // Caltrops asks for the recipient's current movement (effect-records.json, Rogue_Caltrops_Tick).
    assert(!v->moving.has_value());
    std::optional<bool> moving = true;
    world.set_moving([&](const std::string& id) -> std::optional<bool> {
        return id == "rogue" ? moving : std::nullopt;
    });
    assert(world.view(11)->moving == true);
    moving = false;
    assert(world.view(11)->moving == false);
    moving = std::nullopt;
    assert(!world.view(11)->moving.has_value());
    assert(!world.view(3)->moving.has_value());
    assert(!world.view(9999));
    world.set_moving({});
    assert(!world.view(11)->moving.has_value());

    // The level the snapshot carries, read as the field the view carries.
    store()["rogue"].snapshot.identity.level = 7;
    assert(world.view(11)->level == 7);
    store()["rogue"].snapshot.identity.level = 50;
    assert(world.view(11)->level == 50);
    store()["rogue"].snapshot.identity.level = 1;
    assert(world.view(11)->level == 1);

    // Its class, as `ECharacterClass` numbers it, for
    // `GetPrimaryArchetype(GetTarget())` (Scorpion Focus's tick): Rogue 5,
    // Mage 8, any case; a name that is no class leaves it unset.
    store()["rogue"].snapshot.identity.class_name = "Rogue";
    assert(world.view(11)->archetype == std::optional<uint8_t>(5));
    store()["rogue"].snapshot.identity.class_name = "mage";
    assert(world.view(11)->archetype == std::optional<uint8_t>(8));
    store()["rogue"].snapshot.identity.class_name = "";
    assert(!world.view(11)->archetype.has_value());
    store()["rogue"].snapshot.identity.class_name = "Warlock";
    assert(!world.view(11)->archetype.has_value());

    // The pool is read at its current, the maximum is read at the maximum.
    store()["rogue"].snapshot.health = {40.0f, 113.0f};
    assert(world.view(11)->health == 40.0f);
    assert(world.view(11)->max_health == 113.0f);
    store()["rogue"].snapshot.health = {113.0f, 113.0f};
    assert(world.view(11)->health == 113.0f);
    assert(world.view(11)->max_health == 113.0f);

    // `set_alignments` (:43): nothing, an empty set, and a set in order.
    world.set_alignments(std::nullopt);
    assert(!world.view(11)->alignments.has_value());
    world.set_alignments(std::vector<uint64_t>{});
    assert(world.view(11)->alignments.has_value());
    assert(world.view(11)->alignments->empty());
    world.set_alignments(std::vector<uint64_t>{0x11, 0x22, 0x33});
    const auto aligned = world.view(11)->alignments;
    assert(aligned.has_value() && aligned->size() == 3);
    assert((*aligned)[0] == 0x11 && (*aligned)[1] == 0x22 && (*aligned)[2] == 0x33);
    // The alignments are the world's, not the character's: the other binding
    // reads the very same set, in the very same order.
    assert(world.view(3)->alignments.has_value());
    assert((*world.view(3)->alignments)[2] == 0x33);
    world.set_alignments(std::nullopt);
    assert(!world.view(11)->alignments.has_value());
    assert(!world.view(3)->alignments.has_value());

    // The effects the world is holding are a copy of the character's list,
    // and a copy of it as it was: a hold after the view was taken is not in
    // the view already taken (:77).
    assert(world.hold_effect(11, effect_named("Burn", at(105.0))).landed());
    assert(world.view(11)->effects.size() == 1);
    assert(world.view(11)->effects[0].name == "Burn");
    assert(world.view(11)->effects[0].item == 1);
    const auto before_hold = world.view(11);
    assert(world.hold_effect(11, effect_named("Glee", at(110.0))).landed());
    assert(before_hold->effects.size() == 1);
    assert(world.view(11)->effects.size() == 2);

    // ── the actors this world does not hold ───────────────────────────────
    //
    // An actor this world never held, and one bound to an id no session
    // holds: the second is a different case, and every call answers for it
    // by handing the id on and taking the refusal that comes back.
    assert(!world.view(9999).has_value());
    world.bind(10, "ghost");
    assert(!world.view(10).has_value());
    assert(!world.alive(10));
    assert(!world.alive(9999));
    assert(!world.hold_effect(10, effect_named("Shell", at(110.0))).landed());
    assert(world.move_stat(10, "Burn", 5.0f, std::nullopt, std::nullopt) == 0.0f);
    assert(world.restore(10, 10.0f) == 0.0f);
    // Neither of the two calls that walk the whole map reaches it: the one
    // binding with no character behind it contributes nothing to either, and
    // the rogue's own clocks are not out at 50.
    assert(world.expired(at(50.0)).empty());
    assert(world.due_ticks(at(50.0)).empty());
    assert(world.view(11)->effects.size() == 2);
    world.unbind(10);
    // Every call over the unbound actor is refused the same way.
    assert(!world.view(10).has_value());
    assert(!world.alive(10));
    assert(!world.hold_effect(10, effect_named("Shell", at(110.0))).landed());
    assert(world.move_stat(10, "Burn", 5.0f, std::nullopt, std::nullopt) == 0.0f);
    assert(world.restore(10, 10.0f) == 0.0f);
    assert(world.view(11).has_value());      // the other bindings are untouched
    assert(world.view(3).has_value());
    assert(world.view(11)->effects.size() == 2);
    // And the two calls that walk the whole map reach nothing for it: the
    // rogue's own clocks are not out at 50, and the ghost is in neither.
    assert(world.expired(at(50.0)).empty());
    assert(world.due_ticks(at(50.0)).empty());
    assert(world.view(11)->effects.size() == 2);
    assert(world.view(3)->effects.empty());

    // ── the stat lambda: the sheet by name, else what effects have moved ──
    //
    // Without design data every name but the two pools the sheet cannot
    // answer falls through to the moved stats, and a name nothing moved
    // reads zero (character_effect_world.h:99-100). The override at :111
    // declares `low` and `high` with no defaults, so every call names both.
    assert(world.move_stat(11, "Burn", 5.0f, std::nullopt, std::nullopt) == 5.0f);
    assert(world.move_stat(11, "Burn", -2.0f, std::nullopt, std::nullopt) == 3.0f);
    assert(world.move_stat(11, "Burn", -100.0f, std::nullopt, std::nullopt) == 0.0f);  // floored with no `low`
    assert(world.move_stat(11, "Burn", 100.0f, std::nullopt, 10.0f) == 10.0f);
    assert(world.move_stat(11, "Burn", 100.0f, 2.0f, 4.0f) == 4.0f);       // `high` after `low`
    assert(world.move_stat(11, "Burn", -1.0f, 4.0f, std::nullopt) == 4.0f);  // `low` alone holds
    assert(world.view(11)->stat("Burn") == 4.0f);
    assert(world.view(11)->stat("Still Nothing") == 0.0f);
    // An empty name is refused outright, and leaves no entry behind.
    assert(world.move_stat(11, "", 5.0f, std::nullopt, std::nullopt) == 0.0f);
    assert(store()["rogue"].snapshot.effect_stats.count("") == 0);
    assert(world.view(11)->stat("") == 0.0f);
    // An actor this world does not hold moves nothing and says zero.
    assert(world.move_stat(9999, "Burn", 5.0f, std::nullopt, std::nullopt) == 0.0f);
    assert(world.move_stat(10, "Burn", 5.0f, std::nullopt, std::nullopt) == 0.0f);
    assert(store()["rogue"].snapshot.effect_stats.at("Burn") == 4.0f);

    // Mana and Stamina are pools, as `view` reads them (Bard sign-off round 3, 2026-09-28: Hymn's `+28 Mana` has to fill the bar the client
    // draws): a positive move fills the pool up to its maximum, a negative one takes from it down to zero, and the answer is the pool's own
    // current value, never a moved stat.
    store()["rogue"].snapshot.mana = {40.0f, 90.0f};
    assert(world.move_stat(11, "Mana", 28.0f, std::nullopt, std::nullopt) == 68.0f);
    assert(world.move_stat(11, "Mana", 100.0f, std::nullopt, std::nullopt) == 90.0f);       // capped at the maximum
    assert(world.move_stat(11, "Mana", -30.0f, std::nullopt, std::nullopt) == 60.0f);
    assert(world.move_stat(11, "Mana", -1000.0f, std::nullopt, std::nullopt) == 0.0f);      // taken down to zero
    assert(store()["rogue"].snapshot.effect_stats.count("Mana") == 0);                      // no moved stat is kept for a pool
    store()["rogue"].snapshot.stamina = {100.0f, 100.0f};
    assert(world.move_stat(11, "Stamina", -25.0f, std::nullopt, std::nullopt) == 75.0f);
    assert(world.move_stat(11, "Stamina", 0.0f, std::nullopt, std::nullopt) == 75.0f);      // a zero move changes nothing and still reads the pool
    assert(store()["rogue"].snapshot.effect_stats.count("Stamina") == 0);
    assert(world.move_stat(9999, "Mana", 5.0f, std::nullopt, std::nullopt) == 0.0f);        // an actor this world does not hold

    // The two pools the sheet cannot answer, read from the snapshot (:91-92): a moved stat of the same name does not take them over. A move
    // leaves none behind (above), so one is put in the store directly, and the pools go back to what the character started with.
    store()["rogue"].snapshot.mana = {90.0f, 90.0f};
    store()["rogue"].snapshot.stamina = {100.0f, 100.0f};
    store()["rogue"].snapshot.effect_stats["Stamina"] = 7.0f;
    store()["rogue"].snapshot.effect_stats["Mana"] = 7.0f;
    assert(world.view(11)->stat("Stamina") == 100.0f);
    assert(world.view(11)->stat("Mana") == 90.0f);
    // The scout's own moved stats are its own: nothing is shared.
    assert(world.view(3)->stat("Stamina") == 100.0f);
    assert(world.view(3)->stat("Mana") == 200.0f);
    assert(world.view(3)->stat("Burn") == 0.0f);
    assert(world.view(3)->level == 7);
    assert(world.view(3)->health == 400.0f);
    assert(world.view(3)->max_health == 400.0f);

    // Design data that names no stat at all changes nothing: the question
    // falls through to the moved stats exactly as before (:93-98).
    aoc::stats::StatDesignData design;   // no definitions loaded
    assert(design.definition_named("Burn") == nullptr);
    world.set_stat_design(&design);
    assert(world.view(11)->stat("Burn") == 4.0f);
    assert(world.view(11)->stat("Still Nothing") == 0.0f);
    assert(world.view(11)->stat("Mana") == 90.0f);
    assert(world.view(11)->stat("Stamina") == 100.0f);
    world.set_stat_design(nullptr);
    assert(world.view(11)->stat("Burn") == 4.0f);

    // A view is a snapshot of the character as it was: the moved stats are
    // captured by value (:82-84), so a move after the fact is not seen by it.
    const auto held = world.view(11);
    assert(world.move_stat(11, "Burn", 7.0f, std::nullopt, std::nullopt) == 11.0f);
    assert(held->stat("Burn") == 4.0f);
    assert(world.view(11)->stat("Burn") == 11.0f);

    // ── alive: a corpse is not standing ───────────────────────────────────
    assert(world.alive(11));
    assert(world.alive(3));
    store()["rogue"].snapshot.dead = true;
    store()["rogue"].snapshot.health = {0.0f, 113.0f};
    assert(!world.alive(11));
    assert(world.alive(3));                     // only that one character died
    assert(world.view(11).has_value());         // a corpse is still a view
    // `has` answers exactly when `view` does, a corpse included, without building one: bound and seated.
    assert(world.has(11) && world.has(3));
    assert(!world.has(9999));                   // never bound
    world.bind(12, "ghost");                    // bound, but no session holds the id
    assert(!world.view(12) && !world.has(12) && !world.alive(12));
    world.unbind(12);
    assert(world.view(11)->health == 0.0f);
    store()["rogue"].snapshot.dead = false;
    store()["rogue"].snapshot.health = {113.0f, 113.0f};
    assert(world.alive(11));

    // ── hold_effect: the result is what the character did ─────────────────
    //
    // The order the engine hands over, kept for the holds below. Its count
    // is set to 42 in the store as a marker: a call for an actor this world
    // does not hold must be refused at :120, before the character is reached
    // at all, and so must not have its order recorded.
    aoc::world::StackOrder in_place;
    in_place.rule = aoc::world::StackRule::StackInPlace;
    in_place.refresh = aoc::world::StackRefresh::ExtendDuration;
    in_place.count = 3;
    in_place.extension = 2.5;
    in_place.in_place_limit = 5;

    const auto refused = world.hold_effect(9999, effect_named("Burn", at(105.0)));
    assert(!refused.landed());
    assert(refused.item() == 0);
    assert(refused.ended.empty() && refused.added.empty() && refused.changed.empty());

    store()["rogue"].last_order.count = 42;
    world.hold_effect(9999, effect_named("Burn", at(105.0)), in_place);
    assert(store()["rogue"].last_order.count == 42);        // never got there
    assert(store()["rogue"].snapshot.status_effects.size() == 2);

    const auto landed = world.hold_effect(11, effect_named("Shell", at(110.0)), in_place);
    assert(landed.landed());
    assert(landed.item() == 3);            // the entry id keeps counting
    assert(landed.added.size() == 1);
    assert(landed.added[0].name == "Shell");
    assert(landed.ended.empty() && landed.changed.empty());
    // The order reached the character as it was given, field for field.
    const auto seen = store()["rogue"].last_order;
    assert(seen.rule == aoc::world::StackRule::StackInPlace);
    assert(seen.refresh == aoc::world::StackRefresh::ExtendDuration);
    assert(seen.count == 3);
    assert(seen.extension == 2.5);
    assert(seen.in_place_limit == 5);
    assert(world.view(11)->effects.size() == 3);
    assert(world.view(11)->effects[2].name == "Shell");

    // A hold with no order of its own is handed the default one, and lands
    // the same way: the order is not what decides the landing here.
    assert(world.hold_effect(11, effect_named("Quiet", at(110.0))).landed());
    assert(store()["rogue"].last_order.rule == aoc::world::StackRule::OverrideAlways);
    assert(store()["rogue"].last_order.count == 1);
    assert(world.view(11)->effects.size() == 4);
    assert(world.view(11)->effects[3].item == 4);

    // A corpse takes no effect, and the entry id is not spent on the try.
    store()["rogue"].snapshot.dead = true;
    const auto on_a_corpse = world.hold_effect(11, effect_named("Wither", at(110.0)));
    assert(!on_a_corpse.landed());
    assert(on_a_corpse.item() == 0);
    assert(world.view(11)->effects.size() == 4);
    store()["rogue"].snapshot.dead = false;
    assert(world.view(11)->effects.size() == 4);
    // The next hold after a corpse is still the fifth entry, not the fourth.
    assert(world.hold_effect(11, effect_named("Rime", at(110.0))).landed());
    assert(world.view(11)->effects[4].item == 5);
    assert(world.view(11)->effects.size() == 5);

    // ── restore: what the heal actually put back ─────────────────────────
    //
    // `restore` has three early returns before the heal (character_effect_
    // world.h:125-127), and all three answer 0. The heal counter is what
    // tells them apart: a heal that reached the character and restored
    // nothing is not the same as a heal never asked for.
    store()["rogue"].heal_calls = 0;
    assert(world.restore(9999, 10.0f) == 0.0f);      // an actor this world does not hold
    assert(store()["rogue"].heal_calls == 0);
    assert(world.restore(10, 10.0f) == 0.0f);        // unbound, as above
    assert(store()["rogue"].heal_calls == 0);
    assert(world.restore(11, 0.0f) == 0.0f);         // nothing to restore
    assert(store()["rogue"].heal_calls == 0);
    assert(world.restore(11, -5.0f) == 0.0f);        // a negative amount is no amount
    assert(store()["rogue"].heal_calls == 0);
    assert(world.view(11)->health == 113.0f);
    assert(world.restore(11, 10.0f) == 0.0f);        // already at the maximum
    assert(store()["rogue"].heal_calls == 1);        // but the heal was asked for
    assert(world.view(11)->health == 113.0f);

    store()["rogue"].snapshot.health = {105.0f, 113.0f};
    assert(world.restore(11, 5.0f) == 5.0f);
    assert(store()["rogue"].heal_calls == 2);
    assert(world.view(11)->health == 110.0f);
    assert(world.restore(11, 1000.0f) == 3.0f);      // capped at the maximum
    assert(store()["rogue"].heal_calls == 3);
    assert(world.view(11)->health == 113.0f);
    assert(world.restore(11, 1.0f) == 0.0f);
    assert(world.view(11)->health == 113.0f);
    // A fraction of an amount is an amount, and the answer is what moved.
    store()["rogue"].snapshot.health = {112.5f, 113.0f};
    assert(world.restore(11, 0.25f) == 0.25f);
    assert(world.view(11)->health == 112.75f);
    // One floating step under the maximum: the whole step is restored.
    store()["rogue"].snapshot.health = {112.0f, 113.0f};
    assert(world.restore(11, 1000.0f) == 1.0f);
    assert(world.view(11)->health == 113.0f);

    // A binding whose character no session holds is refused too, and for the
    // same reason: there is no `before` to measure the heal against.
    world.bind(10, "ghost");
    store()["rogue"].heal_calls = 0;
    assert(world.restore(10, 10.0f) == 0.0f);
    assert(store()["rogue"].heal_calls == 0);
    world.unbind(10);

    store()["rogue"].heal_calls = 0;
    store()["rogue"].snapshot.dead = true;
    assert(world.restore(11, 50.0f) == 0.0f);        // a corpse is not healed
    assert(store()["rogue"].heal_calls == 0);
    assert(world.view(11)->health == 113.0f);
    store()["rogue"].snapshot.dead = false;
    assert(world.restore(11, 0.0f) == 0.0f);
    assert(store()["rogue"].heal_calls == 0);

    // ── expired: every binding, in actor order, each effect under its own ──
    //
    // What the store holds at this point: the five effects put on the rogue
    // above, whose clocks read 105, 110, 110, 110 and 110, and nothing at
    // all on the scout.
    world.unbind(11);
    world.bind(20, "rogue");
    world.bind(5, "scout");
    world.bind(30, "ghost");           // a binding with no character behind it
    assert(world.view(20)->effects.size() == 5);
    assert(world.view(20)->effects[0].name == "Burn");
    assert(world.view(20)->effects[1].name == "Glee");
    assert(world.view(20)->effects[2].name == "Shell");
    assert(world.view(20)->effects[3].name == "Quiet");
    assert(world.view(20)->effects[4].name == "Rime");
    assert(world.view(5)->effects.empty());
    assert(world.view(30) == std::nullopt);   // a binding is not a character

    // Not one clock has run out, and a clock a moment short of its end is
    // not out: `reap` takes `<= now`, so 104.5 leaves the 105 alone.
    assert(world.expired(at(50.0)).empty());
    assert(world.view(20)->effects.size() == 5);
    assert(world.expired(at(104.5)).empty());
    assert(world.view(20)->effects.size() == 5);

    // On its own clock exactly, the first effect goes and only the first.
    const auto one = world.expired(at(105.0));
    assert(one.size() == 1);
    assert(one[0].first == 20);
    assert(one[0].second.name == "Burn");
    assert(one[0].second.item == 1);
    assert(world.view(20)->effects.size() == 4);
    assert(world.expired(at(105.0)).empty());   // nothing is reaped twice

    // Give each character an effect of its own with one clock, so that the
    // only thing that can order the pairs is the module walking its
    // bindings: `actors_` is a std::map keyed by actor id
    // (character_effect_world.h:150), so they come back ascending, 5 first,
    // and the binding with no character behind it contributes nothing.
    assert(world.hold_effect(5, effect_named("Glee", at(200.0))).landed());
    assert(world.hold_effect(5, effect_named("Bleed", at(110.0))).landed());
    assert(world.hold_effect(20, effect_named("Rime", at(110.0))).landed());
    const auto gone = world.expired(at(110.0));
    // Five on the rogue -- the four at 110 it had, plus the Rime just put on
    // -- and one on the scout, in the map's actor order.
    assert(gone.size() == 6);
    assert(gone[0].first == 5  && gone[0].second.name == "Bleed" && gone[0].second.item == 2);
    assert(gone[1].first == 20 && gone[1].second.name == "Glee"  && gone[1].second.item == 2);
    assert(gone[2].first == 20 && gone[2].second.name == "Shell" && gone[2].second.item == 3);
    assert(gone[3].first == 20 && gone[3].second.name == "Quiet" && gone[3].second.item == 4);
    assert(gone[4].first == 20 && gone[4].second.name == "Rime"  && gone[4].second.item == 5);
    assert(gone[5].first == 20 && gone[5].second.name == "Rime"  && gone[5].second.item == 6);
    // The scout's own effect at 200 is not among them.
    assert(world.view(5)->effects.size() == 1);
    assert(world.view(5)->effects[0].name == "Glee");
    assert(world.view(5)->effects[0].item == 1);
    assert(world.view(20)->effects.empty());
    assert(world.expired(at(110.0)).empty());

    // ── a corpse's effects: all of them, but a granted passive ───────────
    //
    // The passive has to be granted while the character is standing: a
    // corpse takes no hold at all, so it can only be found the other way
    // round. Reap the scout under a new actor id, so the report has to be
    // read back under the actor this world has bound it to now.
    world.unbind(5);
    world.bind(21, "scout");
    assert(world.view(21)->effects.size() == 1);     // the Glee at 200, moved over
    assert(world.hold_effect(21, effect_named("Shell", at(500.0))).landed());
    auto passive = effect_named("General_Stamina_Passive", at(500.0));
    passive.granted = true;
    assert(world.hold_effect(21, passive).landed());
    // The scout's own entry ids have run 1 (the Glee), 2 (the Bleed, reaped)
    // and count on from there.
    assert(world.view(21)->effects.size() == 3);
    assert(world.view(21)->effects[1].item == 3);
    assert(world.view(21)->effects[2].item == 4);
    assert(world.view(21)->effects[2].granted);
    // Nothing is out yet, and the character is standing: nothing is reaped.
    assert(world.expired(at(100.0)).empty());
    assert(world.view(21)->effects.size() == 3);

    store()["scout"].snapshot.dead = true;
    const auto corpse = world.expired(at(100.0));
    assert(corpse.size() == 2);
    assert(corpse[0].first == 21 && corpse[0].second.name == "Glee" && corpse[0].second.item == 1);
    assert(corpse[1].first == 21 && corpse[1].second.name == "Shell" && corpse[1].second.item == 3);
    assert(world.view(21)->effects.size() == 1);
    assert(world.view(21)->effects[0].name == "General_Stamina_Passive");
    assert(world.view(21)->effects[0].granted);
    assert(world.expired(at(100.0)).empty());   // the passive stays, dead or not
    assert(world.expired(at(600.0)).size() == 1);   // and it goes on its own clock
    assert(world.view(21)->effects.empty());
    store()["scout"].snapshot.dead = false;

    // A corpse takes no effect at all, wherever it stands.
    store()["scout"].snapshot.dead = true;
    assert(!world.hold_effect(21, effect_named("Shell", at(500.0))).landed());
    assert(world.view(21)->effects.empty());
    store()["scout"].snapshot.dead = false;
    assert(world.hold_effect(21, effect_named("Shell", at(500.0))).landed());
    assert(world.view(21)->effects.size() == 1);
    assert(world.view(21)->effects[0].item == 5);   // the count never starts over

    // ── due_ticks: one tick per effect, the clock set from now ────────────
    auto ticking = effect_named("Conflagrating", at(500.0));
    ticking.tick_seconds = 0.5;
    ticking.next_tick = at(100.5);
    assert(world.hold_effect(21, ticking).landed());
    assert(world.hold_effect(20, effect_named("Quiet", at(500.0))).landed());
    assert(world.view(21)->effects.size() == 2);
    // A quarter of a second short of its own clock: nothing is due, and
    // nothing has moved.
    assert(world.due_ticks(at(100.25)).empty());
    assert(world.view(21)->effects[1].next_tick == at(100.5));

    const auto ticked = world.due_ticks(at(100.5));
    assert(ticked.size() == 1);              // only the one with a clock
    assert(ticked[0].first == 21);
    assert(ticked[0].second.name == "Conflagrating");
    // `due` stamps `last_tick` after the copy is pushed, so the copy handed
    // back for the first tick still carries the epoch (world/status_effects
    // .h:95-98 says so of the stamp, and the fixture copies in that order).
    assert(ticked[0].second.last_tick.time_since_epoch().count() == 0);
    // The clock is set from now, not from what it should have been, so the
    // next tick is half a second on rather than where it was already due.
    assert(world.view(21)->effects[1].name == "Conflagrating");
    assert(world.view(21)->effects[1].next_tick == at(101.0));
    assert(world.view(21)->effects[1].last_tick == at(100.5));
    assert(world.due_ticks(at(100.75)).empty());      // not come round yet
    const auto again = world.due_ticks(at(101.0));
    assert(again.size() == 1);
    assert(again[0].first == 21);
    // This copy carries the previous tick's stamp, which is 100.5 and not
    // 101.0: the same rule, read the second time round.
    assert(again[0].second.last_tick == at(100.5));
    assert(world.view(21)->effects[1].next_tick == at(101.5));
    assert(world.view(21)->effects[1].last_tick == at(101.0));
    assert(world.view(21)->effects.size() == 2);      // a tick leaves it standing

    // An effect that ticks but was never given a clock of its own never
    // comes round, however late the time asked of it is.
    auto unscheduled = effect_named("Unscheduled", at(500.0));
    unscheduled.tick_seconds = 2.0;
    assert(world.hold_effect(21, unscheduled).landed());
    assert(world.view(21)->effects.size() == 3);
    assert(world.view(21)->effects[2].name == "Unscheduled");
    assert(world.due_ticks(at(101.25)).empty());
    assert(world.view(21)->effects[2].next_tick.time_since_epoch().count() == 0);

    // A corpse's effects do not tick.
    store()["scout"].snapshot.dead = true;
    assert(world.due_ticks(at(200.0)).empty());
    assert(world.view(21)->effects.size() == 3);
    assert(world.view(21)->effects[1].next_tick == at(101.5));
    store()["scout"].snapshot.dead = false;

    // An unbound world reaps and ticks nothing, and leaves the character it
    // no longer holds exactly as it found it.
    const auto held_by_21 = store()["scout"].snapshot.status_effects;
    assert(held_by_21.size() == 3);
    world.unbind(21);
    assert(world.due_ticks(at(200.0)).empty());
    // 200 is short of every clock in the world, so nothing is reaped for the
    // one binding that is left over the rogue either -- but the scout's three
    // are all out by now, and are still standing: nothing reached them.
    assert(world.expired(at(200.0)).empty());
    assert(world.view(21) == std::nullopt);
    assert(!world.alive(21));
    assert(store()["scout"].snapshot.status_effects.size() == 3);
    assert(store()["scout"].snapshot.status_effects[1].next_tick == at(101.5));
    // The bindings left are untouched by the one that was removed.
    assert(world.view(20)->effects.size() == 1);
    assert(world.view(30) == std::nullopt);

    // And bound again, the character is reachable once more: everything on
    // it is out, and the three come off in the order they went on. The
    // rogue's own Quiet is out too, and comes off under its own actor first
    // -- 20 before 21, the map's order again.
    world.bind(21, "scout");
    const auto last = world.expired(at(600.0));
    assert(last.size() == 4);
    assert(last[0].first == 20 && last[0].second.name == "Quiet" && last[0].second.item == 7);
    assert(last[1].first == 21 && last[1].second.name == "Shell" && last[1].second.item == 5);
    assert(last[2].first == 21 && last[2].second.name == "Conflagrating" && last[2].second.item == 6);
    assert(last[3].first == 21 && last[3].second.name == "Unscheduled" && last[3].second.item == 7);
    assert(world.view(21)->effects.empty());
    assert(world.view(20)->effects.empty());
    assert(world.expired(at(600.0)).empty());

    std::cout << "character_effect_world: bind/unbind/actor_of over rogue and scout, "
              << "pools 113/90/100 read by the stat lambda, move_stat floored at 0 and at "
              << "`low` and capped at `high`, restore 5 then 3 then 0.25, 5 reaped in "
              << "ascending actor order, a corpse keeps only its granted passive, and one "
              << "tick at 100.5 with its next at 101.0\n";
    return 0;
}
