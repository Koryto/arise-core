#include "features/combat/net/pet_effect_world.h"
#include "features/combat/data/effect_shields.h"

#include <algorithm>

namespace aoc::net {

PetEffectWorld::PetEffectWorld(IPetEffectSink& sink) : sink_(sink) {}

uint64_t PetEffectWorld::bind(uint64_t actor) {
    if (!actor) return 0;
    Entry fresh;
    fresh.generation = ++next_generation_;
    actors_.insert_or_assign(actor, std::move(fresh));
    return next_generation_;
}

void PetEffectWorld::unbind(uint64_t actor) { actors_.erase(actor); }

uint64_t PetEffectWorld::generation(uint64_t actor) const {
    const auto it = actors_.find(actor);
    return it == actors_.end() ? 0 : it->second.generation;
}

std::vector<aoc::world::StatusEffect> PetEffectWorld::held_effects(uint64_t actor) const {
    const auto it = actors_.find(actor);
    return it == actors_.end() ? std::vector<aoc::world::StatusEffect>{} : it->second.status.effects;
}

const aoc::world::EffectHolder* PetEffectWorld::holder(uint64_t actor) const {
    const auto it = actors_.find(actor);
    return it == actors_.end() ? nullptr : &it->second.status;
}

const aoc::world::StatusEffect* PetEffectWorld::find(uint64_t actor, uint32_t item) const {
    const auto it = actors_.find(actor);
    if (it == actors_.end() || !item) return nullptr;
    for (const auto& effect : it->second.status.effects)
        if (effect.item == item) return &effect;
    return nullptr;
}

std::optional<aoc::world::EffectTargetView> PetEffectWorld::view(uint64_t actor) const {
    const auto it = actors_.find(actor);
    if (it == actors_.end()) return std::nullopt;
    auto out = sink_.pet_view(actor);
    if (!out) return std::nullopt;
    // Legacy summon/kit slots stay in ActivePet and are not re-applied here.
    out->effects.insert(out->effects.end(), it->second.status.effects.begin(), it->second.status.effects.end());
    out->stat = [base = out->stat, moved = it->second.moved](const std::string& name) {
        const auto found = moved.find(name);
        return (base ? base(name) : 0.0f) + (found == moved.end() ? 0.0f : found->second);
    };
    return out;
}

bool PetEffectWorld::alive(uint64_t actor) const {
    const auto health = actors_.contains(actor) ? sink_.pet_health(actor) : std::nullopt;
    return health && *health > 0;
}

float PetEffectWorld::move_stat(uint64_t actor, const std::string& stat, float by,
                               std::optional<float> low, std::optional<float> high) {
    const auto it = actors_.find(actor);
    const auto current = it != actors_.end() ? sink_.pet_view(actor) : std::nullopt;
    if (!current || stat.empty()) return 0;
    if (stat == "Mana") return sink_.pet_move_stat(actor, stat, by, low, high);
    const auto base = current->stat_of(stat);
    auto& moved = it->second.moved[stat];
    auto value = std::max(low.value_or(0.0f), base + moved + by);
    if (high) value = std::min(*high, value);
    moved = value - base;
    return value;
}

aoc::world::HoldResult PetEffectWorld::hold_effect(uint64_t actor, aoc::world::StatusEffect effect,
                                                  const aoc::world::StackOrder& order) {
    const auto it = actors_.find(actor);
    if (it == actors_.end() || !alive(actor)) return {};
    return it->second.status.hold(std::move(effect), order);
}

float PetEffectWorld::restore(uint64_t actor, float amount) {
    return amount > 0 && alive(actor) ? sink_.pet_restore(actor, amount) : 0.0f;
}

double PetEffectWorld::shielding_flare_damage(uint64_t actor, double amount, bool magical,
                                             std::chrono::steady_clock::time_point now) const {
    const auto it = actors_.find(actor);
    if (!magical || !(amount > 0) || it == actors_.end() || !alive(actor)) return amount;
    double factor = 1;
    for (const auto& effect : it->second.status.effects) {
        if (effect.name != "Cleric_DivineFlare_Shielding"
            || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        for (const auto& [stat, value] : effect.moved)
            if (stat == "MagicalMitigation")
                // CL439850 stat-definitions.json: MagicalMitigation has
                // multiply_stat_mods and multiply_compliment both true.
                // Fold each held entry, never the adapter's additive total.
                factor *= std::max(0.0, 1.0 - static_cast<double>(value));
    }
    return amount * factor;
}

double PetEffectWorld::mitigated_damage(uint64_t actor, double amount, bool magical,
                                            std::chrono::steady_clock::time_point now) const {
    const auto it = actors_.find(actor);
    if (!(amount > 0) || it == actors_.end() || !alive(actor)) return amount;
    double factor = 1;
    for (const auto& effect : it->second.status.effects) {
        if (effect.removed
            || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        for (const auto& [stat, value] : effect.moved)
            // These stat definitions multiply complements, just as the
            // existing Shielding Flare adapter does for MagicalMitigation.
            if (stat == "Mitigation" || stat == (magical ? "MagicalMitigation" : "PhysicalMitigation"))
                factor *= std::max(0.0, 1.0 - static_cast<double>(value));
    }
    return amount * factor;
}

std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> PetEffectWorld::expired(
        std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> out;
    for (auto& [actor, entry] : actors_)
        for (auto& effect : entry.status.reap(now, alive(actor))) out.emplace_back(actor, std::move(effect));
    return out;
}

std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> PetEffectWorld::due_ticks(
        std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> out;
    for (auto& [actor, entry] : actors_) {
        if (!alive(actor)) continue;
        for (auto& effect : entry.status.due(now)) out.emplace_back(actor, std::move(effect));
    }
    return out;
}

float PetEffectWorld::absorb(uint64_t actor, float amount, std::chrono::steady_clock::time_point now) {
    const auto it = actors_.find(actor);
    if (it == actors_.end() || !alive(actor) || !(amount > 0)) return amount;
    const auto taken = aoc::combat::spend_effect_shields(it->second.status.effects, amount, now);
    if (taken > 0) move_stat(actor, "TempHealth", -taken, 0.0f, std::nullopt);
    return amount;
}

}  // namespace aoc::net
