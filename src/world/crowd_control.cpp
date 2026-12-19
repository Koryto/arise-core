// Holds the bodies moved out of crowd_control.h.
// The header's own file comment explains the thing.
#include "world/crowd_control.h"
#include "features/live_rates/data/balance_settings.h"

namespace aoc::world {

bool locks(const StatusEffect& effect) {
    if (stuns(effect)) return true;
    if (EffectContext::tagged(effect.tags, kTrippedTag)
        && EffectContext::tagged(effect.tags, kHardConstraintTag))
        return true;
    if (aoc::balance::incapacitated_locks_players()
        && EffectContext::tagged(effect.tags, kIncapacitatedTag)
        && EffectContext::tagged(effect.tags, kHardConstraintTag))
        return true;
    if (aoc::balance::is_guard_break_stun_effect(effect.record, effect.name))
        return true;
    return false;
}

const StatusEffect* standing_lock(const std::vector<StatusEffect>& effects,
                                  std::chrono::steady_clock::time_point now) {
    const auto found = std::find_if(effects.begin(), effects.end(), [&](const StatusEffect& on) {
        return locks(on) && on.expires.time_since_epoch().count() && on.expires > now;
    });
    return found == effects.end() ? nullptr : &*found;
}

bool relevant_crowd_control(const aoc::abilities::CrowdControlRecord& record) {
    if (record.applied_status == 15) return false;
    if (record.snares()) return true;
    return record.request() == aoc::protocol::emit::CrowdControlAnimationRequest::kCustom
        || aoc::protocol::emit::CrowdControlStateCodec::end_lead(
        static_cast<uint8_t>(record.request())).has_value();
}

bool wire_status_crowd_control(const aoc::abilities::CrowdControlRecord& record) {
    return record.applied_status != 0 && !record.displaces() && !relevant_crowd_control(record);
}

const aoc::abilities::CrowdControlRecord* own_crowd_control(
        const StatusEffect& effect,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    const auto* record = effect_records.find(effect.name);
    if (!record || !record->crowd_control_id) return nullptr;
    return crowd_control_records.find(record->crowd_control_id);
}

bool locks_abilities(const std::vector<StatusEffect>& effects,
                            std::chrono::steady_clock::time_point now,
                            const aoc::abilities::EffectRecordCatalog& effect_records,
                            const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    if (standing_lock(effects, now)) return true;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        // No `Debuff.Incapacitated` carve-out here (playtest ae69bf64, kept by
        // the 2026-10-01 merge): a slept creature does not swing -- see
        // crowd_control.h's file comment.
        const auto* record = resolved_crowd_control(effect, effect_records, crowd_control_records);
        if (record && record->disables_abilities()) return true;
    }
    return false;
}

bool locks_movement(const std::vector<StatusEffect>& effects,
                           std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    if (standing_lock(effects, now)) return true;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        // Nor here: a slept creature does not chase either.
        const auto* record = own_crowd_control(effect, effect_records, crowd_control_records);
        if (record && record->disables_movement()) return true;
    }
    return false;
}

bool locks_rotation(const std::vector<StatusEffect>& effects,
                           std::chrono::steady_clock::time_point now,
                           const aoc::abilities::EffectRecordCatalog& effect_records,
                           const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    if (standing_lock(effects, now)) return true;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        // Rotation, like movement, is a status bit even with no animation.
        const auto* record = own_crowd_control(effect, effect_records, crowd_control_records);
        if (record && record->disables_rotation()) return true;
    }
    return false;
}

float movement_scale(const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
                            const aoc::abilities::EffectRecordCatalog& effect_records,
                            const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    if (locks_movement(effects, now, effect_records, crowd_control_records)) return 0.0f;
    const auto state = aoc::protocol::emit::CrowdControlStateCodec::combined(standing_crowd_control(
        effects, now, effect_records, crowd_control_records, [](const StatusEffect&) { return 0.0; }));
    return std::clamp(1.0f - state.snare_value, 0.0f, 1.0f);
}

std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_displacements(
        const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> out;
    for (const auto& effect : effects) {
        if (!effect.expires.time_since_epoch().count() || effect.expires <= now) continue;
        const auto* record = own_crowd_control(effect, effect_records, crowd_control_records);
        if (!record || !record->displaces_from_source() || relevant_crowd_control(*record)) continue;
        aoc::protocol::emit::CrowdControlStateCodec::StandingLock lock;
        lock.record_id = record->id;
        lock.applied_status = record->applied_status;
        out.push_back(lock);
    }
    return out;
}

std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_status_locks(
        const std::vector<StatusEffect>& effects, std::chrono::steady_clock::time_point now,
        const aoc::abilities::EffectRecordCatalog& effect_records,
        const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> out;
    for (const auto& effect : effects) {
        if (effect.removed) continue;
        const bool timed = effect.expires.time_since_epoch().count() != 0;
        if (timed && effect.expires <= now) continue;
        const auto* eff_record = effect_records.find(effect.name);
        if (!eff_record || (!timed && !eff_record->infinite_duration) || !eff_record->crowd_control_id) continue;
        const auto* record = crowd_control_records.find(eff_record->crowd_control_id);
        if (!record || !wire_status_crowd_control(*record)) continue;
        aoc::protocol::emit::CrowdControlStateCodec::StandingLock lock;
        lock.record_id = record->id;
        lock.applied_status = record->applied_status;
        out.push_back(lock);
    }
    return out;
}

}  // namespace aoc::world
