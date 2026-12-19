#include "features/professions/data/certification_rules.h"

namespace aoc::professions {
namespace {

const aoc::world::CertificationRecord* record_of_tier(const aoc::world::LevelingCatalog& catalog, int tier) {
    for (const auto& record : catalog.certifications())
        if (record.tier == tier) return &record;
    return nullptr;
}

int tier_held(const aoc::world::LevelingCatalog& catalog, const HeldCertifications& held, uint64_t type) {
    const auto it = held.find(type);
    return catalog.tier_of(it == held.end() ? catalog.starting_certification() : it->second).value_or(0);
}

}  // namespace

std::string CapAudit::summary() const {
    std::string out;
    for (const auto& breach : breaches) {
        if (!out.empty()) out += ", ";
        out += breach.tier_name + " " + std::to_string(breach.held) + "/" + std::to_string(breach.limit);
    }
    return out;
}

CapAudit audit_caps(const aoc::world::LevelingCatalog& catalog, const HeldCertifications& held) {
    CapAudit audit;
    for (const auto& record : catalog.certifications()) {
        if (record.tier <= 0 || !record.maximum_allowable) continue;
        int holders = 0;
        for (const auto& entry : held)
            if (tier_held(catalog, held, entry.first) >= record.tier) ++holders;
        if (holders > *record.maximum_allowable)
            audit.breaches.push_back({record.tier, record.name, holders, *record.maximum_allowable});
    }
    return audit;
}

CertificationChange promotion(const aoc::world::LevelingCatalog& catalog, const aoc::world::LevelingType& type,
                              int64_t experience, const HeldCertifications& held, bool capped) {
    const int current = tier_held(catalog, held, type.id);
    const auto* from = record_of_tier(catalog, current);
    const auto* to = record_of_tier(catalog, current + 1);
    if (!from || !to) return {nullptr, "You already hold the highest certification in this profession."};
    if (type.level_for(experience) < static_cast<uint32_t>(from->max_level))
        return {nullptr, "You must reach level " + std::to_string(from->max_level) + " before you can be promoted."};
    for (int tier = 1; capped && tier <= to->tier; ++tier) {
        const auto* record = record_of_tier(catalog, tier);
        if (!record || !record->maximum_allowable) continue;
        int holders = 1;  // this profession, at the target tier
        for (const auto& entry : held)
            if (entry.first != type.id && tier_held(catalog, held, entry.first) >= tier) ++holders;
        if (holders > *record->maximum_allowable)
            return {nullptr, "You can hold " + record->name + " in at most " +
                                 std::to_string(*record->maximum_allowable) + " professions."};
    }
    return {to, {}};
}

CertificationChange demotion(const aoc::world::LevelingCatalog& catalog, uint64_t certification) {
    const auto tier = catalog.tier_of(certification).value_or(0);
    const auto* to = tier > 0 ? record_of_tier(catalog, tier - 1) : nullptr;
    if (!to) return {nullptr, "You hold no certification to give up in this profession."};
    return {to, {}};
}

}  // namespace aoc::professions
