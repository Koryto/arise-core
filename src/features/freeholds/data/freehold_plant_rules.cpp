#include "features/freeholds/data/freehold_plant_rules.h"

#include "features/freeholds/data/freehold_layout.h"

#include <cmath>
#include <cstddef>

namespace aoc::freeholds {

namespace {

double reach_of(PlantKind kind) {
    return kind == PlantKind::Tree ? FreeholdPlantRules::kTreeReachCm : FreeholdPlantRules::kCropReachCm;
}

// The distance across the ground, x and y only.
double across(const std::array<double, 3>& a, const std::array<double, 3>& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

PlantVerdict refused(PlantRefusal why, const FreeholdEstate* estate = nullptr) {
    PlantVerdict verdict;
    verdict.refusal = why;
    verdict.estate = estate;
    return verdict;
}

// Whether `inner` lies inside `outer` on every axis. The boxes are half open (min <= p < max), so one lies inside the other when it
// starts no earlier and ends no later on each axis.
bool lies_inside(const EstateBox& inner, const EstateBox& outer) {
    for (size_t axis = 0; axis < 3; ++axis) {
        if (inner.min[axis] < outer.min[axis] || inner.max[axis] > outer.max[axis]) return false;
    }
    return true;
}

// The estate that holds a spot out of the several whose boxes do: the one whose box lies inside every other holder's, the innermost of
// a nest. Null when none does (the boxes overlap without nesting) or when two do (equal boxes lie inside each other): the rules cannot
// tell which estate is meant. design/freehold-estates.json has one overlap, Halcyon_M_49 inside Halcyon_M_119 (docs/freeholds.md,
// "Planting", Decision 7).
const FreeholdEstate* innermost_holder(const std::vector<const FreeholdEstate*>& holders) {
    const FreeholdEstate* found = nullptr;
    for (const FreeholdEstate* candidate : holders) {
        if (!candidate->box) continue;
        bool inside_all = true;
        for (const FreeholdEstate* other : holders) {
            if (other != candidate && !(other->box && lies_inside(*candidate->box, *other->box))) {
                inside_all = false;
                break;
            }
        }
        if (!inside_all) continue;
        if (found) return nullptr;  // two lie inside each other
        found = candidate;
    }
    return found;
}

}  // namespace

const char* describe(PlantRefusal why) {
    switch (why) {
        case PlantRefusal::None: return "accepted";
        case PlantRefusal::NoEstate: return "the spot lies in no estate";
        case PlantRefusal::SeveralEstates: return "the spot lies in several estates and the rules cannot tell which is meant";
        case PlantRefusal::NotOwner: return "the planter does not own the estate";
        case PlantRefusal::OutsideCylinderRadius: return "too far across the ground from the planter";
        case PlantRefusal::OutsideCylinderHeight: return "too far above or below the planter";
        case PlantRefusal::OnHouse: return "the plant would stand in the house";
        case PlantRefusal::OnWell: return "the plant would stand in the well";
        case PlantRefusal::EstateFull: return "the estate holds as many plants as it may";
        case PlantRefusal::TooClose: return "another plant stands too close";
    }
    return "refused";
}

PlantVerdict FreeholdPlantRules::judge(const FreeholdEstateCatalog& estates, const PlantRequest& request,
                                       const std::function<bool(const FreeholdEstate&)>& owns,
                                       const std::vector<PlantStanding>& standing) {
    // 1. One estate holds the spot, and the planter owns it. Where several boxes hold it and they nest, the innermost estate is the one:
    // the owner of Halcyon_M_49 plants inside M_49's box, which lies inside Halcyon_M_119's, and the owner of M_119 is refused there as
    // not the owner. Boxes that overlap without nesting leave the rules unable to tell which estate is meant.
    const auto holders = estates.containing(request.at[0], request.at[1], request.at[2]);
    if (holders.empty()) return refused(PlantRefusal::NoEstate);
    const FreeholdEstate* holder = holders.size() == 1 ? holders.front() : innermost_holder(holders);
    if (!holder) return refused(PlantRefusal::SeveralEstates);
    const FreeholdEstate& estate = *holder;
    if (!owns || !owns(estate)) return refused(PlantRefusal::NotOwner, &estate);

    // 2. The placement cylinder around the planter, with the client's own arithmetic (protocol-ref and :774-776): the
    // floor of the flat distance at most the radius plus 5, the difference in height at most half the cylinder's. Written as "passes
    // only if", so that a number that is not a number refuses: NaN fails every comparison.
    if (!(std::floor(across(request.planter, request.at)) <= kCylinderRadiusCm + kCylinderSlackCm))
        return refused(PlantRefusal::OutsideCylinderRadius, &estate);
    if (!(std::fabs(request.planter[2] - request.at[2]) <= kCylinderHalfHeightCm))
        return refused(PlantRefusal::OutsideCylinderHeight, &estate);

    const double reach = reach_of(request.kind);

    // 3. The footprint clear of the house, where one stands, and of the well, both in the Blueprint's frame. An estate with no
    // placement has nothing standing on it. The well stands on every estate that has a placement (FreeholdBuildings::place_of); the
    // house only where house_stands lets it and the estate's size names a Blueprint (FreeholdBuildings::building_for). Touching is
    // accepted, as it is between two plants.
    if (estate.placement) {
        const EstatePlacement& placement = *estate.placement;
        const FreeholdTransform origin{placement.x, placement.y, placement.z, placement.yaw};
        const FreeholdTransform local = FreeholdLayout::to_blueprint_frame(origin, request.at[0], request.at[1], request.at[2]);
        const auto variant = FreeholdLayout::variant_of(estate.name);
        if (variant && FreeholdLayout::house_stands(*variant, placement.spread, placement.house_decal_depth)) {
            if (FreeholdLayout::house_bounds(*variant).distance_xy(local.x_cm, local.y_cm) < reach)
                return refused(PlantRefusal::OnHouse, &estate);
        }
        if (FreeholdLayout::well_bounds().distance_xy(local.x_cm, local.y_cm) < reach) return refused(PlantRefusal::OnWell, &estate);
    }

    // 4. Fewer than kMaxPlants on the estate.
    size_t on_estate = 0;
    for (const PlantStanding& other : standing) {
        if (other.estate == estate.id) ++on_estate;
    }
    if (on_estate >= kMaxPlants) return refused(PlantRefusal::EstateFull, &estate);

    // 5. No plant closer than the two reaches added, measured across the ground.
    for (const PlantStanding& other : standing) {
        if (other.estate == estate.id && across(request.at, other.at) < reach + reach_of(other.kind))
            return refused(PlantRefusal::TooClose, &estate);
    }

    PlantVerdict verdict;
    verdict.estate = &estate;
    return verdict;
}

}  // namespace aoc::freeholds
