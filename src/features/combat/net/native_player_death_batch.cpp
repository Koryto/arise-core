#include "features/combat/net/native_player_death_batch.h"

#include <stdexcept>
#include <utility>

namespace aoc::net {

NativePlayerDeathBatch::NativePlayerDeathBatch(world_state::WorldState& characters, Sink sink)
    : characters_(characters), sink_(std::move(sink)) {
    if (!sink_.actor_valid || !sink_.owner_dies || !sink_.remove_death_effects)
        throw std::invalid_argument("native player death phases are incomplete");
}

NativePlayerDeathBatch::~NativePlayerDeathBatch() {
    try { finish(); }
    catch (...) {
        if (sink_.unwinding_error) {
            try { sink_.unwinding_error(std::current_exception()); }
            catch (...) {} // a destructor cannot replace an active exception
        }
    }
}

NativePlayerDeathBatch::Lease NativePlayerDeathBatch::admit(
    const std::string& character_id, uint64_t actual_instigator) {
    if (finishing_) throw std::logic_error("target appended during native death flush");
    const auto lease = characters_.begin_native_death_scope(character_id, actual_instigator);
    if (!lease) throw std::logic_error("admitted native target has no Character session");
    try { leases_.push_back(*lease); }
    catch (...) {
        // Construction did not change Health. Undo this newly appended
        // object if vector growth fails rather than abandoning its scope.
        characters_.release_native_death_scope(*lease, sink_.actor_valid);
        throw;
    }
    return *lease;
}

bool NativePlayerDeathBatch::damage(const Lease& lease, float amount, float floor) {
    return characters_.damage_native(lease, amount, floor);
}

void NativePlayerDeathBatch::finish() {
    if (finishing_) return;
    finishing_ = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{finishing_};
    std::exception_ptr failure;
    const auto attempt = [&](const auto& call) {
        try { call(); }
        catch (...) { if (!failure) failure = std::current_exception(); }
    };
    // Forward object destruction is intentional. Component pops its current
    // stack top; repeated recipient objects are neither deduped nor reversed.
    while (next_ < leases_.size()) {
        const auto lease = leases_[next_++];
        std::optional<Notice> notice;
        attempt([&] { notice = characters_.release_native_death_scope(lease, sink_.actor_valid); });
        while (notice && characters_.native_death_lease_current(lease)) {
            attempt([&] { sink_.owner_dies(lease, *notice); });
            // Either phase may synchronously remove/replace this session.
            // A new Character with the same ID is never the old UObject.
            if (!characters_.native_death_lease_current(lease)) break;
            attempt([&] { sink_.remove_death_effects(lease, *notice); });
            if (!characters_.native_death_lease_current(lease)) break;
            world::Character::NativeDeathCompletion complete;
            attempt([&] { complete = characters_.finish_native_death_notice(lease, *notice, sink_.actor_valid); });
            if (complete.transitioned && sink_.actor_transitioned)
                attempt([&] { sink_.actor_transitioned(lease); });
            notice = std::move(complete.repeated);
        }
    }
    if (failure) std::rethrow_exception(failure);
}

} // namespace aoc::net
