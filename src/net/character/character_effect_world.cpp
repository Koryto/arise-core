// Holds the bodies moved out of character_effect_world.h.
// The header's own file comment explains the thing.
#include "net/character/character_effect_world.h"

#include "world/effect_clock.h"

#include <algorithm>
#include <chrono>

namespace aoc::net {

void CharacterEffectWorld::bind(uint64_t actor, std::string character_id) {
        unbind(actor);
        unbind_character(character_id);
        by_character_[character_id] = actor;
        actors_[actor] = std::move(character_id);
}

void CharacterEffectWorld::unbind(uint64_t actor) {
        const auto it = actors_.find(actor);
        if (it == actors_.end()) return;
        by_character_.erase(it->second);
        actors_.erase(it);
}

void CharacterEffectWorld::unbind_character(const std::string& character_id) {
        const auto it = by_character_.find(character_id);
        if (it == by_character_.end()) return;
        actors_.erase(it->second);
        by_character_.erase(it);
}

std::optional<uint64_t> CharacterEffectWorld::actor_of(const std::string& character_id) const {
        const auto it = by_character_.find(character_id);
        return it == by_character_.end() ? std::nullopt : std::optional<uint64_t>(it->second);
}

std::optional<aoc::world::EffectTargetView> CharacterEffectWorld::view(uint64_t actor) const {
        const auto id = character_of(actor);
        if (!id) return std::nullopt;
        // Not a snapshot of the character: the view needs the pools, the level and class, the effects and the two stat
        // tables, and `effect_target` copies those alone (a snapshot copies the sheet's other vectors and maps too).
        auto target = characters_.effect_target(*id);
        if (!target) return std::nullopt;
        aoc::world::EffectTargetView out;
        out.health = target->health.current;
        out.max_health = target->health.maximum;
        out.level = static_cast<int>(target->level);
        out.elite_rank = 0;   // a character has no star rating
        // Its class, for `GetPrimaryArchetype` (Scorpion Focus's tick). An
        // unknown name stays unset, so the question is refused, not "None".
        if (const auto number = aoc::world::archetype_number(target->class_name))
            out.archetype = number;
        // (playtest, ae69bf64) And what the ability path put on, once each.
        // Without these the engine was blind to half of what stands on a
        // character: Stealth's own break reaction never fired, a poison's
        // on-hit reaction never fired, and `GetEffectCount(GetInstigator(),
        // Rogue_Advantage)` read zero with Advantage on -- which locked
        // Lacerate, Kick and Flurry and took Stab's stealth bonus away.
        out.effects = std::move(target->effects);
        out.sheet_held = std::move(target->sheet_held);
        // A stat by name: the sheet's value when the design names the stat
        // and the sheet carries it -- `DisableReduction`,
        // `HealingReceivedAddMult` -- and otherwise what effects have moved
        // under that name, which is all a mob ever has.
        out.stat = [sheet = std::move(target->sheet_stats), hidden = std::move(target->hidden_combat_stats),
                    moved = std::move(target->effect_stats),
                    design = design_, mana = target->mana.current,
                    max_mana = target->mana.maximum, stamina = target->stamina.current,
                    max_stamina = target->stamina.maximum](const std::string& name) -> float {
            // The two vitals the sheet cannot answer. It carries their maxima
            // and never their current values -- those are pools -- so
            // `GetStat(GetSource(), Stamina) >= 1.0`, which is what
            // `General_Sprint` and `General_Guard` ask of the character using
            // them, read zero with the bar full and refused both
            // (found live 2026-09-22). Health comes through `out.health`.
            if (name == "Stamina") return stamina;
            if (name == "Mana") return mana;
            if (design)
                if (const auto* definition = design->definition_named(name)) {
                    const auto it = std::find_if(sheet.begin(), sheet.end(),
                                                 [&](const auto& stat) { return stat.stat_id == definition->id; });
                    if (it != sheet.end()) return it->value;
                    const auto hit = std::find_if(hidden.begin(), hidden.end(),
                                                  [&](const auto& stat) { return stat.stat_id == definition->id; });
                    if (hit != hidden.end()) return hit->value;
                }
            if (name == "MaxMana" && max_mana > 0.0f) return max_mana;
            if (name == "MaxStamina" && max_stamina > 0.0f) return max_stamina;
            const auto it = moved.find(name);
            return it == moved.end() ? 0.0f : it->second;
        };
        out.alignments = alignments_;
        if (moving_) out.moving = moving_(*id);
        return out;
}

// Bound and seated, which is when `view` answers (`effect_target` is nullopt only for an id no session holds).
bool CharacterEffectWorld::has(uint64_t actor) const {
        const auto it = actors_.find(actor);
        return it != actors_.end() && characters_.dead(it->second).has_value();
}

// The death flag alone, not a snapshot of the whole character: asked of every recipient of every hit.
bool CharacterEffectWorld::alive(uint64_t actor) const {
        const auto id = character_of(actor);
        if (!id) return false;
        return characters_.living(*id);
}

float CharacterEffectWorld::move_stat(uint64_t actor, const std::string& stat, float by,
                                      std::optional<float> low, std::optional<float> high) {
        const auto id = character_of(actor);
        if (!id) return 0.0f;
        // Mana and Stamina are the pools, as `view` reads them: a hit's
        // `+28 Mana` fills the bar. Kept as a moved stat it went nowhere the
        // client draws (Bard sign-off round 3, 2026-09-28: Hymn's Mana).
        // Health reaches here only for explicit flat transfers (e.g. Bard_Misc_Gambit).
        if (stat == "Health") {
            if (by > 0) characters_.restore(*id, aoc::world::Vital::Health, by);
            else if (by < 0) {
                const float cur = characters_.read_id(*id, [](const auto& c) { return c.health().current; }).value_or(0.0f);
                const float floor = low.value_or(0.0f);
                const float drop = std::max(0.0f, std::min(-by, cur - floor));
                if (drop > 0.0f) characters_.take(*id, aoc::world::Vital::Health, drop);
            }
            return characters_.read_id(*id, [](const auto& c) { return c.health().current; }).value_or(0.0f);
        }
        if (stat == "Mana" || stat == "Stamina") {
            const auto vital = stat == "Mana" ? aoc::world::Vital::Mana : aoc::world::Vital::Stamina;
            if (by > 0) characters_.restore(*id, vital, by);
            else if (by < 0) characters_.take(*id, vital, -by);
            const auto now = characters_.find(*id);
            if (!now) return 0.0f;
            return (vital == aoc::world::Vital::Mana ? now->mana : now->stamina).current;
        }
        return characters_.move_effect_stat(*id, stat, by, low, high);
}

aoc::world::HoldResult CharacterEffectWorld::hold_effect(uint64_t actor, aoc::world::StatusEffect effect,
                                                         const aoc::world::StackOrder& order) {
        const auto id = character_of(actor);
        if (!id) return {};
        // (playtest, ae69bf64) A removal (`EffectEngine::take_off` holds it
        // again already over) of an effect the ability path put on: taken
        // off there. Handed to the status list instead it would be added
        // dead and reaped a tick later, firing its expiry for an effect that
        // never stood there.
        const bool over = effect.expires.time_since_epoch().count()
                          && effect.expires <= aoc::world::EffectClock::now();
        if (over && effect.record) {
            const auto snapshot = characters_.find(*id);
            const bool in_status = snapshot && std::any_of(
                snapshot->status_effects.begin(), snapshot->status_effects.end(),
                [&](const auto& held) { return held.name == effect.name; });
            // Both, where both put it on: Stealth's own hit puts Rogue_Stealth
            // on through the engine beside the ability path's, and a break
            // that took only one left the rogue invisible.
            if (characters_.has_effect(*id, effect.record)) {
                const bool removed = characters_.remove_effect(*id, effect.record);
                if (!in_status) {
                    // Reported the way the holder reports an entry replaced
                    // by its id -- the one entry, changed -- which is all
                    // `take_off` asks (`HoldResult::landed`). Nothing was
                    // added to the status list and nothing there ended.
                    aoc::world::HoldResult out;
                    if (removed) out.changed.push_back(std::move(effect));
                    return out;
                }
            }
        }
        return characters_.hold_status(*id, std::move(effect), order);
}

float CharacterEffectWorld::restore(uint64_t actor, float amount) {
        const auto id = character_of(actor);
        if (!id || !(amount > 0)) return 0.0f;
        return characters_.heal_effect(*id, amount);
}

std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> CharacterEffectWorld::expired(
        std::chrono::steady_clock::time_point now) {
        if (actors_.empty()) return {};
        return characters_.reap_status_batch(actors_, now);
}

std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> CharacterEffectWorld::due_ticks(
        std::chrono::steady_clock::time_point now) {
        if (actors_.empty()) return {};
        return characters_.due_status_batch(actors_, now);
}

}  // namespace aoc::net
