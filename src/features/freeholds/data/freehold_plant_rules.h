#pragma once
// Where a Rooting Ball's plant may stand: docs/freeholds.md, "Planting", Decisions 7 and 8, as one verdict from what it is given --
// the planter, the spot, the plants already in the ground and whether the planter owns the estate. The client's ghost goes green only
// when CheckForValidPlacement (the physical check) and CanPlaceFreeholdPlaceable (the estate, the owner and the count) both pass
// (protocol notes, protocol-ref); neither refuses a spot for the house or the well, the count it keeps is one this
// server never sends, and a stand-in's ghost says nothing of the plant's own spot. So the server keeps the whole list itself, here. Values
// and geometry only: no network, no database, no state.
//
// The verdict asks in this order and answers with the first refusal:
//   1. one estate holds the spot -- where several boxes hold it and they nest, the innermost -- and the planter owns it;
//   2. the placement cylinder around the planter (the Deployable's PlacementCylinderRadius and PlacementCylinderHeight);
//   3. the plant's footprint is clear of the house, where one stands (FreeholdLayout::house_stands), and of the well;
//   4. the estate holds fewer than kMaxPlants plants;
//   5. no plant stands closer than the two footprints' reaches added.
// A footprint is this server's model of it: a circle on the ground around the plant's point, of the reach of its kind. The house and
// the well are boxes in the Blueprint's frame (FreeholdLayout::house_bounds, well_bounds) and a footprint that overlaps one in x and y
// is inside it, on it or under it, so z is not asked. The estates, the layout and the plant catalog are data the caller hands in;
// nothing here reads a file or keeps a plant.
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_plant_catalog.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace aoc::freeholds {

/// Why a spot is refused, in the order the verdict asks.
enum class PlantRefusal : uint8_t {
    None,                  // accepted
    NoEstate,              // the spot lies in no estate
    SeveralEstates,        // in several whose boxes overlap there without one lying inside all the others: the rules cannot tell which is meant
    NotOwner,              // the planter does not own the estate that holds the spot
    OutsideCylinderRadius, // too far across the ground from the planter
    OutsideCylinderHeight, // too far above or below the planter
    OnHouse,               // the footprint overlaps the house, which stands
    OnWell,                // the footprint overlaps the well
    EstateFull,            // the estate already holds kMaxPlants plants
    TooClose,              // another plant's footprint would touch this one's
};

/// The log's words for a refusal ("accepted" for None): one wording for the planting's log and the plant store's.
const char* describe(PlantRefusal why);

/// What the planter asks: where they stand, where the plant goes and what it is.
struct PlantRequest {
    /// The planter's root, centimetres: the pawn's translation, which CheckForValidPlacement measures the cylinder from
    /// (protocol-ref, the pawn transform's +0x20..+0x30).
    std::array<double, 3> planter{};
    /// Where the plant stands, centimetres: the 735's translation.
    /// The estate is looked for at this point, as the client looks for its own (protocol-ref hands the point to the
    /// restrictions, protocol-ref looks the estate up at it).
    std::array<double, 3> at{};
    PlantKind kind = PlantKind::Crop;
};

/// A plant already in the ground.
struct PlantStanding {
    int64_t estate = 0;             // FreeholdEstate::id of the estate it stands on
    std::array<double, 3> at{};     // centimetres
    PlantKind kind = PlantKind::Crop;
};

struct PlantVerdict {
    PlantRefusal refusal = PlantRefusal::None;
    /// The estate that holds the spot, from the moment one does (the innermost, where several boxes hold it and they nest): set for an
    /// accepted spot and for every refusal but NoEstate and SeveralEstates. Points into the catalog `judge` was given.
    const FreeholdEstate* estate = nullptr;

    bool accepted() const { return refusal == PlantRefusal::None; }
};

class FreeholdPlantRules {
public:
    /// The most plants one estate holds. The client refuses when the owner's count is not below the estate record's
    /// MaxPlaceableCount (protocol-ref); it is 32 in all 250 records of the archive's FreeholdEstate.json, and retail's
    /// dialogue says "up to 32 diffrent crops" (node 5285; docs/freeholds.md, "Planting"). The count is a property this server never
    /// sends, so the client's own refusal never fires and this limit is the server's. A character owns at most one estate, so a
    /// count for the owner and one for the estate are the same.
    static constexpr size_t kMaxPlants = 32;

    /// The placement cylinder of all 38 BP_PPG Deployable records: PlacementCylinderRadius 1000 and PlacementCylinderHeight 800 (the
    /// oak's, Deployable.json:3386-3387). The client takes the flat distance from the pawn's root to the plant and accepts it when its
    /// floor is at most the radius plus 5 (protocol-ref), and the difference in height when it is at most half the cylinder's
    /// height (:774-776). The client measures to the centre of the preview mesh's bounds in x and y; the server has only the 735's
    /// point and measures to that (docs/freeholds.md, "Planting").
    static constexpr double kCylinderRadiusCm = 1000;
    static constexpr double kCylinderSlackCm = 5;
    static constexpr double kCylinderHalfHeightCm = 400;

    /// How far a plant's footprint reaches from its point across the ground, by kind. The Footprint components the 38 BP_PPG Blueprints
    /// author (design/freehold-plantables.json, "footprint"): on the 23 Plant_* records a box of half extents 250 x 250 x 100, on 12 of
    /// the 14 trees a capsule of radius 400 and half height 600. The Weeping willow (a box of half extents 600 x 600 x 300) and the
    /// Western larch (a sphere of radius 800) reach farther and are not modelled; each takes its kind's. Two footprints touch when
    /// their points are the reaches added apart: 500 between two crops, 650 between a tree and a crop, 800 between two trees. This
    /// server's choice, derived from the authored sizes and not read from retail (docs/freeholds.md, "Footprints").
    static constexpr double kCropReachCm = 250;
    static constexpr double kTreeReachCm = 400;

    /// The verdict. The estate that holds the spot is the one whose box holds it; where several do and one box lies inside all the
    /// others, that estate holds it, so the owner of Halcyon_M_49 (whose box, design/freehold-estates.json:49, lies inside Halcyon_M_119's,
    /// :40) plants in M_49's box and the owner of M_119 is refused there as NotOwner. Boxes that overlap without nesting, or are equal,
    /// refuse with SeveralEstates. `owns` is asked once, with that estate, and a false (or an empty function) refuses with
    /// NotOwner; the caller answers it from the owners it holds. `standing` is every plant the caller knows, of any estate: only the
    /// ones whose `estate` is the one that holds the spot count, so the store's locked re-check can hand in the estate's rows alone.
    /// A footprint that merely touches the house, the well or another plant's footprint is accepted: 500 cm between two crops is
    /// accepted and 499 refused.
    static PlantVerdict judge(const FreeholdEstateCatalog& estates, const PlantRequest& request,
                              const std::function<bool(const FreeholdEstate&)>& owns, const std::vector<PlantStanding>& standing);
};

}  // namespace aoc::freeholds
