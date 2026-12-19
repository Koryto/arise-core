#pragma once
// Support effects on an existing summoned pet. Pools and its base view
// stay in ActivePet; this adapter owns only the new standing status entries.
#include "world/effect_clock.h"
#include "world/status_effects.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::net {

class IPetEffectSink {
public:
    virtual ~IPetEffectSink() = default;
    virtual std::optional<aoc::world::EffectTargetView> pet_view(uint64_t actor) const = 0;
    /// The pet's health alone, for `alive`, which the effect pass asks of every bound pet twice a pass
    /// (`expired`, `due_ticks`): a whole view builds the owner's sheet and alignments. From `pet_view` unless the
    /// owner reads it more cheaply.
    virtual std::optional<float> pet_health(uint64_t actor) const {
        const auto view = pet_view(actor);
        return view ? std::optional<float>(view->health) : std::nullopt;
    }
    virtual float pet_restore(uint64_t actor, float amount) = 0;
    // Mana is ActivePet's real pool. Other status stats belong to the adapter.
    virtual float pet_move_stat(uint64_t actor, const std::string& stat, float by,
                               std::optional<float> low, std::optional<float> high) = 0;
};

// Accessed under the server's connection lock, alongside ActivePet. A fresh
// binding is a new lifetime even when its actor number is reused.
class PetEffectWorld final : public aoc::world::IEffectWorld {
public:
    explicit PetEffectWorld(IPetEffectSink& sink);
    uint64_t bind(uint64_t actor);
    void unbind(uint64_t actor);
    uint64_t generation(uint64_t actor) const;
    std::vector<aoc::world::StatusEffect> held_effects(uint64_t actor) const;
    // Entry `item` of `actor` where it is held, not a copy; null when it holds none. Good until the next hold or reap.
    const aoc::world::StatusEffect* find(uint64_t actor, uint32_t item) const;
    // `actor`'s effects where they are held, not a copy; null when it is not bound. Good until the next hold or reap.
    const aoc::world::EffectHolder* holder(uint64_t actor) const;

    std::optional<aoc::world::EffectTargetView> view(uint64_t actor) const override;
    // Bound and still the sink's pet: `pet_health` answers exactly when `pet_view` does, without the view's sheet.
    bool has(uint64_t actor) const override { return actors_.contains(actor) && sink_.pet_health(actor).has_value(); }
    bool alive(uint64_t actor) const override;
    float move_stat(uint64_t actor, const std::string& stat, float by,
                    std::optional<float> low, std::optional<float> high) override;
    aoc::world::HoldResult hold_effect(uint64_t actor, aoc::world::StatusEffect effect,
                                     const aoc::world::StackOrder& order = {}) override;
    float restore(uint64_t actor, float amount) override;
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> expired(
        std::chrono::steady_clock::time_point now) override;
    std::vector<std::pair<uint64_t, aoc::world::StatusEffect>> due_ticks(
        std::chrono::steady_clock::time_point now) override;

    // Draws down this bridge's held TempHealth shields in entry order.
    // Returns the damage left for the unchanged pet health path.
    float absorb(uint64_t actor, float amount,
                 std::chrono::steady_clock::time_point now = aoc::world::EffectClock::now());
    // Shielding Flare's native MagicalMitigation is a complement multiplier
    // on the already computed blow, with no new pet base stat.
    double shielding_flare_damage(uint64_t actor, double amount, bool magical,
                 std::chrono::steady_clock::time_point now = aoc::world::EffectClock::now()) const;
    double mitigated_damage(uint64_t actor, double amount, bool magical,
                 std::chrono::steady_clock::time_point now = aoc::world::EffectClock::now()) const;

private:
    struct Entry {
        uint64_t generation = 0;
        aoc::world::EffectHolder status;
        std::map<std::string, float> moved;
    };
    IPetEffectSink& sink_;
    std::map<uint64_t, Entry> actors_;
    uint64_t next_generation_ = 0;
};

}  // namespace aoc::net
