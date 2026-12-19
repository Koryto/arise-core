#pragma once
// The plants, stones and trees a settlement's layout props plant around the
// node (docs/gathering-wire.md "Node-layout foliage"). The client builds them
// itself, from the chosen NodeAssetDefinitions' ContainedAssets, into an
// InstancedFoliageActor named IFA_NodeLayoutReplicator_<node guid>_<N> when
// the NodeLayoutReplicator opens; it binds gather state to them only through
// an AIntrepidStateIFA of the same name that the server opens, exactly like a
// world foliage cell. This class answers what that actor carries: the
// IntrepidGatherableFISMC components, their species and their instances'
// world positions, for a node at a level.
//
// design/node-foliage.json (design generator) holds, per
// NodeAssetDefinition, its FoliageType keys in ContainedAssets order. Which
// definition a prop shows at a level is NodeLayoutCatalog's own rule
// (`items`, `chosen_definition`), reused here, never re-derived.
#include "features/nodes/data/node_layout_catalog.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::world {

struct NodeFoliageComponent {
    // The IntrepidGatherableFISMC's FName number: the 0-based running index
    // over the FoliageType keys of every chosen definition, in layout-prop
    // order and then key order; a key whose FoliageType an earlier key already
    // planted adds its instances to that component and takes no number (the
    // desert towns' palms, #1737). Only a key whose FoliageType spawns an
    // IntrepidGatherableFISMC gets a component; the others leave a gap
    // (verified against the Winstead capture, whose twenty components are
    // #0,1,3,5,7-10,12-23: src/protocol/tools/captured_node_ifa_winstead_f720.json).
    int32_t number = 0;
    std::string dde_record_name;   // e.g. "Tree_Oak_Medium_3"
    uint64_t dde_record_id = 0;    // the species' FGatheringFoliageDataRecordBase
    // World position of every instance, cm, in the order the definition lists
    // them: the OriginalInstanceIndex order (live reach check, 559 harvests with
    // no refusal, docs/gathering-wire.md "The instance order").
    std::vector<std::array<double, 3>> positions;
    bool operator==(const NodeFoliageComponent&) const = default;
};

struct NodeFoliage {
    // The IFA's placement, retail's own rule (nine of nine numbers over the
    // Winstead, Joeva and Wildport captures, docs/gathering-wire.md
    // "Node-layout foliage"): x and y the centre of the bounding box of ALL
    // ContainedAssets instances (meshes included) of the chosen definitions,
    // from the definitions' hulls; z the centre of the gatherable instances'
    // heights. `half_extent_cm` is how far, from that centre, the farthest
    // gatherable instance lies on either axis: the open range.
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double half_extent_cm = 0;
    double yaw_deg = 0;   // the node's own yaw: SerializeNewActor and FRepMovement both carry it
    std::vector<NodeFoliageComponent> components;
    bool operator==(const NodeFoliage&) const = default;
};

// One instance of a NodeFoliage that stands off the ground: its component (index into `components`), its
// OriginalInstanceIndex and how far over (+) or under (-) the ground it is, cm.
struct NodeFoliageOffGround {
    size_t component = 0;
    uint32_t instance = 0;
    double off_cm = 0;
};

// The instances of `plant` more than `tolerance_cm` over or under `ground(x, y)` (world z). A point the ground
// answers nothing for is kept. Retail's own data puts them there: NA_Riverlands_Anvils_Daffodil_N0_N3 is laid for
// Layout_Flat_D's landscape and reused unchanged on Layout_River_C's, where 47 of its 49 daffodils float up to 14 m
// or are buried up to 24 m (#1465).
std::vector<NodeFoliageOffGround> off_ground(const NodeFoliage& plant, double tolerance_cm,
                                             const std::function<std::optional<double>(double, double)>& ground);

class NodeFoliageCatalog {
public:
    // A missing file is one warning and an empty catalog: no node plants
    // anything the server could open.
    static NodeFoliageCatalog load(const std::filesystem::path& design_dir);

    size_t size() const { return definitions_.size(); }

    // `node`'s foliage at `level` (culture and season as NodeLayoutReplicators
    // passes them). Empty `components` when the node's layout plants none.
    NodeFoliage plant(const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season,
                      const NodeLayoutCatalog& layouts) const;

    // "IFA_NodeLayoutReplicator_<node guid, decimal>_<level>": the suffix is
    // the node's current level (live probe of the client's GObjects,
    // 2026-10-12; docs/node-layout-wire.md "Foliage").
    static std::string ifa_name(int64_t node_guid, int level);

private:
    struct Type {
        std::string dde_record_name;
        uint64_t dde_record_id = 0;
    };
    struct Key {
        std::optional<size_t> type;                    // null: takes a number, plants no component
        std::vector<std::array<double, 3>> instances;  // node-local, cm
    };
    struct Definition {
        std::vector<Key> keys;                         // its FoliageType keys
        std::vector<std::array<double, 2>> hull;       // x, y of all its instances, convex hull, node-local
    };
    std::vector<Type> types_;
    std::map<int64_t, Definition> definitions_;        // NodeAssetDefinition guid
    mutable std::set<int64_t> warned_;
};

}  // namespace aoc::world
