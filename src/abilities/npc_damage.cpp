#include "abilities/npc_damage.h"

#include "protocol/emit/hit_confirmation_codec.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace aoc::abilities {
namespace {

bool same_ignoring_case(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

// A multiplier as the sheet has it, or its base of 1 when that is not a
// positive number.
double multiplier(const NpcStatRead& read, std::string_view name) {
    const auto value = read ? read(name) : std::nullopt;
    return value && std::isfinite(*value) && *value > 0 ? *value : 1.0;
}

// An additive term or a chance as the sheet has it, or 0.
double additive(const NpcStatRead& read, std::string_view name) {
    const auto value = read ? read(name) : std::nullopt;
    return value && std::isfinite(*value) ? *value : 0.0;
}

// A share of a blow -- a critical or block mitigation -- as the sheet has it,
// held to its record's `value_min` of 0; 1 when the sheet has none.
double share(const NpcStatRead& read, std::string_view name) {
    const auto value = read ? read(name) : std::nullopt;
    return value && std::isfinite(*value) ? std::max(0.0, *value) : 1.0;
}

double clamp01(double chance) { return std::isfinite(chance) ? std::clamp(chance, 0.0, 1.0) : 0.0; }

}  // namespace

bool has_tag(const std::vector<std::string>& tags, std::string_view tag) {
    for (const auto& candidate : tags) {
        if (same_ignoring_case(candidate, tag)) return true;
        if (candidate.size() > tag.size() && candidate[tag.size()] == '.'
            && same_ignoring_case(std::string_view(candidate).substr(0, tag.size()), tag))
            return true;
    }
    return false;
}

NpcHitSchool npc_hit_school(const std::vector<std::string>& tags, double physical_power, double magical_power) {
    const bool physical_tag = has_tag(tags, "Element.Physical");
    const bool magical_tag = has_tag(tags, "Element.Magical");
    const bool physical_override = has_tag(tags, "ability.PhysicalScalingOverride");
    const bool magical_override = has_tag(tags, "ability.MagicalScalingOverride");
    // The server's old rule: the larger power, ties to magical.
    const auto larger = magical_power >= physical_power ? NpcSchool::Magical : NpcSchool::Physical;

    NpcHitSchool school;
    school.tagged = physical_tag || magical_tag;
    school.defence = physical_tag ? NpcSchool::Physical : magical_tag ? NpcSchool::Magical : larger;
    if (physical_override != magical_override) {
        school.power = physical_override ? NpcSchool::Physical : NpcSchool::Magical;
    } else if (has_tag(tags, "ability.SwapStatScaling")) {
        // CL439850 146159BAE..146159BBC reads both profile powers and
        // uses COMISS/SETAE: HighestScaling chooses Physical on equality.
        school.power = physical_power >= magical_power ? NpcSchool::Physical : NpcSchool::Magical;
        school.swapped = true;
    } else {
        school.power = school.defence;
    }
    return school;
}

NpcAttackerStats npc_attacker_stats(const NpcStatRead& npc, NpcSchool school) {
    const bool magical = school == NpcSchool::Magical;
    NpcAttackerStats stats;
    stats.power = std::max(0.0, additive(npc, magical ? "MagicalPower" : "PhysicalPower"));
    stats.power_mult = multiplier(npc, "PowerMult");
    stats.damage_mult = multiplier(npc, "DamageMult");
    stats.school_power_mult = multiplier(npc, magical ? "MagicalPowerMult" : "PhysicalPowerMult");
    stats.damage_add_mult = additive(npc, "DamageAddMult");
    stats.power_add_mult = additive(npc, "PowerAddMult");
    stats.school_power_add_mult = additive(npc, magical ? "MagicalPowerAddMult" : "PhysicalPowerAddMult");
    stats.accuracy = additive(npc, magical ? "MagicalAccuracy" : "PhysicalAccuracy");
    stats.crit_chance = additive(npc, magical ? "MagicalCriticalChance" : "PhysicalCriticalChance");
    stats.crit_power = multiplier(npc, magical ? "MagicalCriticalPower" : "PhysicalCriticalPower");
    stats.penetration = share(npc, magical ? "MagicalPenetration" : "PhysicalPenetration");
    return stats;
}

NpcTargetStats npc_target_stats(const NpcStatRead& player, NpcSchool school) {
    const bool magical = school == NpcSchool::Magical;
    NpcTargetStats stats;
    stats.mitigation = multiplier(player, magical ? "MagicalMitigation" : "PhysicalMitigation");
    stats.evasion = additive(player, magical ? "MagicalEvasion" : "PhysicalEvasion");
    stats.crit_avoidance = additive(player, magical ? "MagicalCriticalAvoidance" : "PhysicalCriticalAvoidance");
    stats.crit_mitigation = share(player, magical ? "MagicalCriticalMitigation" : "PhysicalCriticalMitigation");
    stats.block_chance = additive(player, magical ? "MagicalBlockChance" : "PhysicalBlockChance");
    stats.block_mitigation = share(player, magical ? "MagicalBlockMitigation" : "PhysicalBlockMitigation");
    return stats;
}

NpcHitChances npc_hit_chances(const NpcAttackerStats& attacker, const NpcTargetStats& target) {
    NpcHitChances chances;
    chances.miss = clamp01(target.evasion - attacker.accuracy);
    chances.crit = clamp01(attacker.crit_chance - target.crit_avoidance);
    chances.block = clamp01(target.block_chance);
    return chances;
}

NpcHitRoll roll_npc_hit(const NpcHitChances& chances, bool may_block, std::mt19937& rolls) {
    std::uniform_real_distribution<double> draw(0.0, 1.0);
    NpcHitRoll roll;
    roll.miss = draw(rolls) < chances.miss;
    if (roll.miss) return roll;
    roll.crit = draw(rolls) < chances.crit;
    if (may_block) roll.block = draw(rolls) < chances.block;
    return roll;
}

double npc_blow_multiplier(const NpcAttackerStats& a) {
    return a.power_mult * a.damage_mult * a.school_power_mult
         * (1.0 + a.damage_add_mult + a.power_add_mult + a.school_power_add_mult);
}

double npc_blow(const NpcBlowInputs& in) {
    if (in.miss) return 0.0;
    double blow = in.coefficient * in.attacker.power * in.level_penalty * in.target.mitigation;
    if (in.multipliers) blow *= npc_blow_multiplier(in.attacker);
    if (in.crit) blow *= in.attacker.crit_power * in.target.crit_mitigation;
    if (in.block) blow *= in.target.block_mitigation;
    return std::isfinite(blow) ? std::max(0.0, blow) : 0.0;
}

uint8_t npc_hit_flags(const NpcHitRoll& roll, bool lethal) {
    namespace emit = aoc::protocol::emit;
    if (roll.miss) return emit::kHitMiss;
    uint8_t flags = 0;
    if (roll.crit) flags |= emit::kHitCrit;
    if (roll.block) flags |= emit::kHitBlock;
    if (lethal) flags |= emit::kHitLethal;
    return flags;
}

bool blow_would_kill(double amount, double absorbed, double health_before) {
    return amount > 0 && amount - absorbed >= health_before;
}

uint8_t player_blow_flags(const NpcHitRoll& roll, bool guarded, bool would_kill) {
    namespace emit = aoc::protocol::emit;
    return static_cast<uint8_t>(npc_hit_flags(roll, would_kill)
                                | (guarded ? emit::kHitBlock | emit::kHitActiveBlock : 0));
}

uint8_t redirect_share_flags(bool would_kill) {
    return static_cast<uint8_t>(npc_hit_flags({}, would_kill) | aoc::protocol::emit::kHitRedirect);
}

uint8_t creature_blow_flags(bool killed, bool crit) {
    NpcHitRoll roll;
    roll.crit = crit;
    return npc_hit_flags(roll, killed);
}

void npc_hit_target(protocol::emit::HitTarget& target, const NpcHitRoll& roll, bool lethal,
                    uint64_t damage_record, double computed, double taken) {
    target.flags |= npc_hit_flags(roll, lethal);
    target.stat_mods.clear();
    if (roll.miss) return;
    target.stat_mods.push_back({damage_record, -static_cast<float>(computed), -static_cast<float>(taken)});
}

protocol::emit::HitInstance npc_recursive_hit(protocol::emit::HitInstance& blow, uint64_t carried_hit,
                                              uint64_t instance) {
    auto carried = blow;
    carried.instance = instance;
    carried.hit_record = carried_hit;
    carried.source = blow.target.component;
    carried.target.normal = std::array<double, 3>{0.0, 0.0, -1.0};
    carried.unnamed_first = false;
    carried.unnamed_second = false;
    blow.target.stat_mods.clear();
    blow.target.flags = 0;
    return carried;
}

protocol::emit::HitInstance npc_on_npc_hit(uint64_t instance, uint64_t hit_record, uint64_t source_type,
                                           uint64_t ability, const protocol::emit::FIntrepidNetworkGUID& attacker,
                                           const protocol::emit::FIntrepidNetworkGUID& victim, double x_cm,
                                           double y_cm, double z_cm, const NpcHitRoll& roll, bool lethal,
                                           uint64_t damage_record, double computed, double taken,
                                           std::optional<std::array<double, 3>> normal) {
    protocol::emit::HitInstance hit;
    hit.instance = instance;
    hit.hit_record = hit_record;
    hit.source_type = source_type;
    hit.source_record = ability;
    hit.instigator = attacker;
    hit.source = attacker;
    hit.target.component = victim;
    hit.target.x_cm = x_cm;
    hit.target.y_cm = y_cm;
    hit.target.z_cm = z_cm;
    hit.target.normal = normal;
    npc_hit_target(hit.target, roll, lethal, damage_record, computed, taken);
    return hit;
}

protocol::emit::HitInstance npc_area_hit(protocol::emit::HitInstance primary, protocol::emit::HitTarget second,
                                         double from_x, double from_y, double from_z) {
    const auto missed = [](const protocol::emit::HitTarget& target) {
        return (target.flags & protocol::emit::kHitMiss) != 0;
    };
    if (missed(primary.target) || missed(second)) return primary;
    const auto away = [](const protocol::emit::HitTarget& target, double x, double y, double z) {
        const double dx = target.x_cm - x, dy = target.y_cm - y, dz = target.z_cm - z;
        return dx * dx + dy * dy + dz * dz;
    };
    // Nearest first. The farther actor is the one additional target.
    if (away(second, from_x, from_y, from_z) < away(primary.target, from_x, from_y, from_z)) {
        primary.additional_targets.insert(primary.additional_targets.begin(), std::move(primary.target));
        primary.target = std::move(second);
    } else {
        primary.additional_targets.push_back(std::move(second));
    }
    return primary;
}

std::optional<std::array<double, 3>> impact_normal(double x, double y, double z, double to_x, double to_y,
                                                   double to_z) {
    const double dx = to_x - x, dy = to_y - y, dz = to_z - z;
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(length > 1e-6) || !std::isfinite(length)) return std::nullopt;
    return std::array<double, 3>{dx / length, dy / length, dz / length};
}

}  // namespace aoc::abilities
