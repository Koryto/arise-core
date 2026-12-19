// Holds the bodies moved out of guard_block.h.
// The header's own file comment explains the thing.
#include "abilities/guard_block.h"

#include <algorithm>
#include <cmath>

namespace aoc::abilities {

double guard_off_angle_deg(double facing_deg, double dx, double dy, double dz, double instigator_radius_cm) {
    constexpr double kDeg = 180.0 / 3.14159265358979323846;
    if (!std::isfinite(facing_deg) || !std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
        return 180.0;
    const double flat = std::hypot(dx, dy);
    double dot = 0;
    if (flat > 1e-8) {
        const double yaw = facing_deg / kDeg;
        dot = std::clamp((std::cos(yaw) * dx + std::sin(yaw) * dy) / flat, -1.0, 1.0);
    }
    const double off = std::acos(dot) * kDeg;
    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double radius = std::isfinite(instigator_radius_cm) ? std::max(0.0, instigator_radius_cm) : 0.0;
    // Zero distance: native has no capsule term (protocol-ref, docs/guard-arc-native.md "The angle"), so the
    // off angle stays at acos(0) = 90 and the strict compare leaves the blow unblocked.
    const double subtended = distance > 1e-8 ? std::atan(radius / distance) * kDeg : 0.0;
    return std::max(0.0, off - subtended);
}

bool guard_covers(double off_angle_deg) {
    if (!std::isfinite(off_angle_deg)) return false;
    return kGuardArcDeg > off_angle_deg;
}

bool guard_in_arc(double facing_deg, const std::array<double, 3>& defender, const std::array<double, 3>& source,
                  double source_radius_cm) {
    return guard_covers(guard_off_angle_deg(facing_deg, source[0] - defender[0], source[1] - defender[1],
                                            source[2] - defender[2], source_radius_cm));
}

double blocked_amount(double unblocked, double block_mitigation) {
    if (!(unblocked > 0)) return 0;
    const double through = std::isfinite(block_mitigation) ? std::clamp(block_mitigation, 0.0, 1.0) : 1.0;
    return unblocked * through;
}

double block_mitigation_of(const std::vector<world::StatValue>& sheet, bool magical) {
    const auto id = magical ? kMagicalBlockMitigationStat : kPhysicalBlockMitigationStat;
    const auto it = std::find_if(sheet.begin(), sheet.end(),
                                 [&](const world::StatValue& value) { return value.stat_id == id; });
    if (it == sheet.end()) return 1.0;
    return std::clamp(static_cast<double>(it->value), 0.0, 1.0);
}

GuardedBlow guard_blow(const HeldDrains& drains, double unblocked, bool magical,
                       const std::vector<world::StatValue>& sheet, double max_health, bool fractional,
                       bool in_arc) {
    GuardedBlow blow;
    blow.guarded = in_arc && guard_blocks(drains);
    if (blow.guarded) {
        blow.mitigation = block_mitigation_of(sheet, magical);
        blow.stamina_cost = guard_stamina_cost(unblocked, max_health);
    }
    const double dealt = blow.guarded ? blocked_amount(unblocked, blow.mitigation) : unblocked;
    blow.amount = fractional ? std::max(0.0, dealt) : std::max(1.0, static_cast<double>(std::lround(dealt)));
    return blow;
}

GuardBlockRecords guard_block_records(const ReactionCatalog& catalog, uint64_t guard_effect) {
    GuardBlockRecords records;
    for (const auto& mod : catalog.hit_mods_of(guard_effect))
        if (mod.name == "bLock") records.hit_mod = mod.id;
    for (const auto& reaction : catalog.reactions_of(guard_effect)) {
        if (reaction.name != "General_Guard_Block_Reaction") continue;
        records.reaction = reaction.id;
        for (const auto& hit : reaction.hits)
            if (hit.name == "General_Guard_Block_Reaction_SelfHit") records.self_hit = hit.id;
    }
    return records;
}

std::optional<protocol::emit::HitInstance> guard_block_reaction(
        const protocol::emit::HitInstance& blow, const GuardBlockRecords& records, uint64_t instance) {
    if (!records.reaction || !records.self_hit) return std::nullopt;
    protocol::emit::HitInstance reaction;
    reaction.instance = instance;
    reaction.hit_record = records.self_hit;
    reaction.source_type = kReactionType;
    reaction.source_record = records.reaction;
    reaction.instigator = blow.target.component;
    reaction.source = blow.target.component;
    reaction.target.component = blow.target.component;
    reaction.target.x_cm = blow.target.x_cm;
    reaction.target.y_cm = blow.target.y_cm;
    reaction.target.z_cm = blow.target.z_cm;
    reaction.unnamed_first = false;
    reaction.unnamed_second = false;
    return reaction;
}

}  // namespace aoc::abilities
