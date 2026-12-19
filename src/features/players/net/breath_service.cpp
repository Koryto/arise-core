#include "features/players/net/breath_service.h"

#include <algorithm>

#include "features/players/data/head_under_water.h"

namespace aoc::players {

void BreathService::observe(CharacterBreath& breath, uint8_t packed_movement_mode,
                            const std::array<double, 3>& location) const {
    breath.head_under_water = head_under_water(packed_movement_mode, location, water_);
}

void BreathService::tick(float dt) {
    sink_.for_each_breath([this, dt](const std::string& client_key, CharacterBreath& breath) {
        // Idle with the head out of the water steps to idle again (the refill clamps to the exact maximum): nothing to
        // ask the sink and nothing to send, for nearly every character of nearly every tick.
        // A General_Drowning still owed its revoke (a death took the character before it surfaced) is not idle.
        if (!breath.head_under_water && !breath.drowning_granted && breath.state.snapshot() == BreathSnapshot{}) return;
        if (!sink_.alive(client_key)) {
            clear(breath, client_key);
            return;
        }
        BreathInput input;
        input.head_under_water = breath.head_under_water;
        input.consumption_rate = sink_.oxygen_consumption_rate(client_key);
        breath.seconds_since_send += std::max(0.0, static_cast<double>(dt));
        act(client_key, breath, breath.state.step(dt, input), false);
    });
}

void BreathService::clear(CharacterBreath& breath, const std::string& client_key) {
    // The place the head was last seen is not where the character is after a teleport, a respawn or a dismount: the
    // next move says.
    breath.head_under_water = false;
    act(client_key, breath, breath.state.clear(), true);
}

void BreathService::forget_head(CharacterBreath& breath) {
    breath.head_under_water = false;
}

void BreathService::act(const std::string& client_key, CharacterBreath& breath, const BreathStep& step, bool closing) {
    // BreathStep promises one edge per time the reserve runs out; grant is idempotent and revoke takes off only what was
    // granted (docs/breath.md), and this passes each on exactly once. The revoke is not the edge's alone: it is owed from
    // the grant until it is paid (release_drowning), because the edge may come when the character is dead.
    if (step.went_empty) {
        sink_.grant_effect(client_key, BreathServiceConstants::kDrowningEffectId);
        breath.drowning_granted = true;
    }
    release_drowning(client_key, breath);
    if (!step.dirty) return;

    const BreathSnapshot& snapshot = breath.state.snapshot();
    // The step that lands on the exact maximum closes the client's bar (PopulateBar protocol-ref: only a fraction of
    // exactly 1 hides it) and the one that lands on zero opens General_Drowning's window: neither may be the send the
    // rate swallows. BreathState lands on the maximum with min(), so the comparison is exact.
    const bool lands_full = snapshot.current_seconds == BreathConstants::kMaxSeconds;
    const bool lands_empty = snapshot.current_seconds <= 0.0f;
    const bool due = breath.seconds_since_send >= BreathServiceConstants::kFloatSendIntervalSeconds;
    if (!(closing || step.breathing_changed || lands_full || lands_empty || due)) return;

    sink_.send_breath(client_key, snapshot.is_breathing, snapshot.current_seconds);
    breath.seconds_since_send = 0.0;
}

void BreathService::release_drowning(const std::string& client_key, CharacterBreath& breath) {
    // General_Drowning is a granted passive, so a death leaves it standing (EffectHolder::reap), and a corpse cannot have an
    // effect taken off (Character::hold_status): a revoke made at the death does nothing and the edge that asked for it is
    // gone, which left it ticking on the respawned character. So the revoke is kept owed until the character is alive.
    if (!breath.drowning_granted || BreathState::is_empty(breath.state.snapshot()) || !sink_.alive(client_key)) return;
    sink_.revoke_effect(client_key, BreathServiceConstants::kDrowningEffectId);
    breath.drowning_granted = false;
}

}  // namespace aoc::players
