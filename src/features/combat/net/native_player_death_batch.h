#pragma once
#include "net/world_state/world_state.h"

#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <vector>

namespace aoc::abilities { class EffectRecordCatalog; class ReactionCatalog; }

namespace aoc::net {
class EffectEngine;

bool native_player_death_supported(const world::CharacterSnapshot& snapshot,
    const abilities::EffectRecordCatalog& records, const abilities::ReactionCatalog& reactions,
    uint64_t guard_hit_mod, std::chrono::steady_clock::time_point now);

void remove_native_death_effects(EffectEngine& engine, const abilities::EffectRecordCatalog& records,
    world::IEffectWorld& effect_world,
    uint64_t actor, std::chrono::steady_clock::time_point now,
    const std::function<bool()>& still_current);

// One actual native hit application. Leases are appended only after each
// target's application admission and released forward after all source hooks
// and recursive hits. Actor validity must not reenter locked WorldState.
class NativePlayerDeathBatch {
public:
    using Lease = world_state::WorldState::NativeDeathLease;
    using Notice = world::Character::NativeDeathNotice;
    struct Sink {
        world::NativeDeathScopes::ActorValid actor_valid;
        std::function<void(const Lease&, const Notice&)> owner_dies;
        std::function<void(const Lease&, const Notice&)> remove_death_effects;
        std::function<void(const Lease&)> actor_transitioned;
        std::function<void(std::exception_ptr)> unwinding_error;
    };

    NativePlayerDeathBatch(world_state::WorldState& characters, Sink sink);
    ~NativePlayerDeathBatch();
    NativePlayerDeathBatch(const NativePlayerDeathBatch&) = delete;
    NativePlayerDeathBatch& operator=(const NativePlayerDeathBatch&) = delete;

    Lease admit(const std::string& character_id, uint64_t actual_instigator);
    bool damage(const Lease& lease, float amount, float floor = 0.0f);
    void finish();

private:
    world_state::WorldState& characters_;
    Sink sink_;
    std::vector<Lease> leases_;
    std::size_t next_ = 0;
    bool finishing_ = false;
};

} // namespace aoc::net
