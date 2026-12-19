#include "features/freeholds/data/freehold_mob_clearance.h"

#include "features/freeholds/data/freehold_layout.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::freeholds {

std::string FreeholdMobClearance::slot_key_of(const aoc::world::NpcPlacement& placement) {
    return !placement.spawn_slot.empty() ? placement.spawn_slot : placement.id;
}

FreeholdMobClearance::IndexSummary FreeholdMobClearance::index_wilderness(
    const aoc::world::MonsterPopulation& wilderness,
    const FreeholdEstateCatalog& estates, double margin_cm) {
    estate_slots_.clear();
    slot_estates_.clear();
    held_slots_.clear();

    IndexSummary summary;
    if (!std::isfinite(margin_cm) || margin_cm <= 0.0 || wilderness.placements.empty()) {
        return summary;
    }

    struct FenceSite {
        int64_t estate_id = 0;
        double origin_x = 0.0;
        double origin_y = 0.0;
        double origin_z = 0.0;
        FreeholdBox fence;
        double cos_yaw = 1.0;
        double sin_yaw = 0.0;
        double broad_radius = 0.0;
    };

    std::vector<FenceSite> sites;
    sites.reserve(estates.size());
    for (const auto& estate : estates.estates()) {
        if (!estate.placement) continue;
        const auto variant = FreeholdLayout::variant_of(estate.name);
        if (!variant ||
            !FreeholdLayout::house_stands(*variant, estate.placement->spread,
                                          estate.placement->house_decal_depth)) {
            continue;
        }
        const FreeholdBox fence = FreeholdLayout::fence_bounds(*variant);
        const double max_x = std::max(std::fabs(fence.min[0]), std::fabs(fence.max[0]));
        const double max_y = std::max(std::fabs(fence.min[1]), std::fabs(fence.max[1]));
        const double yaw_rad = estate.placement->yaw * std::numbers::pi / 180.0;
        sites.push_back(FenceSite{
            estate.id,
            estate.placement->x,
            estate.placement->y,
            estate.placement->z,
            fence,
            std::cos(yaw_rad),
            std::sin(yaw_rad),
            std::hypot(max_x, max_y) + margin_cm,
        });
    }
    if (sites.empty()) return summary;

    for (const auto& placement : wilderness.placements) {
        if (placement.boss || placement.rare_spawn) continue;
        const std::string key = slot_key_of(placement);
        for (const auto& site : sites) {
            const double dx = placement.x_cm - site.origin_x;
            const double dy = placement.y_cm - site.origin_y;
            if (std::fabs(dx) > site.broad_radius || std::fabs(dy) > site.broad_radius) continue;
            if (std::fabs(placement.z_cm - site.origin_z) > kFreeholdMobExclusionVerticalCm) continue;
            const double lx = dx * site.cos_yaw + dy * site.sin_yaw;
            const double ly = -dx * site.sin_yaw + dy * site.cos_yaw;
            if (lx >= static_cast<double>(site.fence.min[0]) - margin_cm &&
                lx <= static_cast<double>(site.fence.max[0]) + margin_cm &&
                ly >= static_cast<double>(site.fence.min[1]) - margin_cm &&
                ly <= static_cast<double>(site.fence.max[1]) + margin_cm) {
                auto& estates_for_slot = slot_estates_[key];
                if (std::find(estates_for_slot.begin(), estates_for_slot.end(), site.estate_id) ==
                    estates_for_slot.end()) {
                    estates_for_slot.push_back(site.estate_id);
                    estate_slots_[site.estate_id].push_back(key);
                }
            }
        }
    }

    // Recompute held_slots_ in case claimed_estates_ was populated before indexing.
    for (const auto& [slot_key, estates_for_slot] : slot_estates_) {
        for (int64_t estate_id : estates_for_slot) {
            if (claimed_estates_.contains(estate_id)) {
                held_slots_.insert(slot_key);
                break;
            }
        }
    }

    summary.indexed_slots = slot_estates_.size();
    summary.estates_with_overlaps = estate_slots_.size();
    return summary;
}

bool FreeholdMobClearance::slot_has_claimed_estate(const std::string& slot_key) const {
    const auto it = slot_estates_.find(slot_key);
    if (it == slot_estates_.end()) return false;
    for (int64_t estate_id : it->second) {
        if (claimed_estates_.contains(estate_id)) return true;
    }
    return false;
}

std::vector<std::string> FreeholdMobClearance::set_claimed(int64_t estate_id, bool claimed) {
    std::vector<std::string> changed;
    const bool was_claimed = claimed_estates_.contains(estate_id);
    if (was_claimed == claimed) return changed;

    if (claimed) claimed_estates_.insert(estate_id);
    else claimed_estates_.erase(estate_id);

    const auto it = estate_slots_.find(estate_id);
    if (it == estate_slots_.end()) return changed;

    for (const auto& slot_key : it->second) {
        const bool was_held = held_slots_.contains(slot_key);
        const bool now_held = slot_has_claimed_estate(slot_key);
        if (was_held == now_held) continue;
        if (now_held) held_slots_.insert(slot_key);
        else held_slots_.erase(slot_key);
        changed.push_back(slot_key);
    }
    return changed;
}

std::vector<std::string> FreeholdMobClearance::sync_claimed(const std::set<int64_t>& claimed_estates) {
    std::vector<std::string> changed;
    claimed_estates_.clear();
    claimed_estates_.insert(claimed_estates.begin(), claimed_estates.end());

    for (const auto& [slot_key, _] : slot_estates_) {
        const bool was_held = held_slots_.contains(slot_key);
        const bool now_held = slot_has_claimed_estate(slot_key);
        if (was_held == now_held) continue;
        if (now_held) held_slots_.insert(slot_key);
        else held_slots_.erase(slot_key);
        changed.push_back(slot_key);
    }
    return changed;
}

bool FreeholdMobClearance::held(const aoc::world::NpcPlacement& placement) const {
    if (held_slots_.empty() || placement.boss || placement.rare_spawn) return false;
    return held_slots_.contains(slot_key_of(placement));
}

bool FreeholdMobClearance::held_slot(std::string_view slot_key) const {
    if (held_slots_.empty()) return false;
    return held_slots_.contains(std::string(slot_key));
}

}  // namespace aoc::freeholds
