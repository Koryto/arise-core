#include "world/stealth_state_probe.h"

#include "world/character.h"

namespace aoc::world {

namespace {

inline void fold_effect_record(uint64_t record_id, StealthState& out) {
    if (grants_stealth(record_id)) out.stealthed = true;
    if (record_id == kMageArcaneEyeRevealEffectId) out.revealed = true;
    if (record_id == kRangerCamouflageEffectId) out.camouflage = true;
}

} // namespace

StealthState StealthStateProbe::inspect(const Character& character) {
    StealthState out;
    for (const auto& effect : character.status().effects) {
        fold_effect_record(effect.record, out);
    }
    for (const auto& running : character.effects()) {
        fold_effect_record(running.effect_id, out);
    }
    return out;
}

} // namespace aoc::world
