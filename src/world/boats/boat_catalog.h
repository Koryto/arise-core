#pragma once
// The ships, the Rowboat and the harbours that take boats (docs/boats.md):
// design/boats.json, written by design generator from the CL439850
// client's CacheDB (vessel templates t337, item values t20, deployables t91,
// stat initializers, ship parts and fish tanks) and from the protocol observations
// (what no record says: the ships' RecordsToLoad, their vehicle bar, the spawn
// delay, the rider's interaction point, the attachments' offsets and the
// components the open exports).
//
// Nothing here talks to the wire or to a database; the server's boats.inl and
// the tests read it the same way.
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world::boats {

/// EEquipSlot's ship slots by the names the design file uses (the SDK's own
/// client type layout values; docs/boats.md 3).
std::optional<uint8_t> equip_slot_named(std::string_view name);
std::string_view equip_slot_name(uint8_t slot);

/// The interaction point a rider gets on by: InteractionInputData[2] of the
/// ship's InteractableComponent (deploy_open_corsair_pkt2669 block 7,
/// row_open_rowboat_pkt555 block 7).
struct BoatRider {
    uint64_t interaction_definition = 0;   // PlayerInteractDefinition.Guid, NavalVessel_Interaction
    std::string socket;                    // AttachmentSocketName, "MountSocket"
    std::string detach_socket;             // DetachmentSocketName, "Detach_Location"
    uint32_t rotation_leaf = 0;            // 24 InteractionRotation (Corsair), 23 Rotation (Rowboat)
    double rotation_yaw = 0;
    /// Optional ship-root-local helm dismount capsule center (cm) when leaving the helm without a teleport override (#2006).
    std::optional<std::array<double, 3>> dismount_offset_cm;
    std::string animation_class;           // "<package>.<Class>", INFERRED (docs/boats.md 3)
};

/// A ship part that is an actor of its own, attached to the hull: a Corsair fish
/// tank in Auxiliary_1/2, the Corsair radar station (deploy_open_fishtank1_pkt2701,
/// deploy_open_fishtank2_pkt2703, deploy_open_radar_pkt2705), or a Caravel potion
/// launcher in Auxiliary_1..4 (BP_NodeCaravel / BP_PotionLauncherBase).
struct BoatAttachment {
    enum class Kind { FishTank, Radar, PotionLauncher };
    Kind kind = Kind::FishTank;
    uint8_t slot = 0;                      // the ship slot whose part puts it there
    std::string class_path;
    std::string socket;                    // "Hull"
    std::array<double, 3> offset_cm{};
    double yaw = 0;
    /// Optional ship-root-local dismount capsule center (cm) when leaving a weapon station without a teleport override
    /// (cooked AttachSocket on CharacterMesh0, verified against retail corsair_ship_entering_radar.pcap pkt=908; #2040).
    std::optional<std::array<double, 3>> dismount_offset_cm;
    /// Optional yaw offset (degrees) added to the vessel's facing when unseating from this station (#2040).
    double dismount_yaw = 0.0;
};

struct BoatPart {
    uint64_t item_id = 0;
    std::string name;
    uint8_t slot = 0;
};

struct VesselPurchase {
    uint64_t value_record = 0;
    uint64_t hull_item_id = 0;             // Ship_Naval_Medium_Hull_Oak
    uint32_t hull_count = 1;
    uint64_t copper = 0;
};

/// One vessel template (t337): the Corsair, retail's, and the Caravel, which
/// was never captured.
struct Vessel {
    uint64_t template_id = 0;
    std::string name, display_name, class_path;
    uint64_t deed_item_id = 0;             // the StabledVehicle_* item a launch puts in the backpack
    uint64_t deployable_id = 0;            // the record 286 names (retail's Corsair: StabledVehicle_Caravel)
    std::string deployable_class_path;
    uint64_t recovery_deployable_id = 0;
    VesselPurchase purchase;
    uint64_t launch_fee_copper = 0;
    std::vector<uint8_t> slots;            // ComponentEquipSlots
    std::vector<std::string> blocked_component_tags;
    std::vector<BoatPart> base_components; // BaseComponentsIds, in the record's order
    std::map<std::string, double> stats;   // the template's own initializer (+ what the wire showed)
    uint32_t fade_start_ms = 0, fade_ms = 0, wreck_ms = 0;
    bool seen_in_retail = false;
    // What the retail wire says (the Corsair's only; empty for the Caravel).
    std::vector<uint64_t> records_to_load;
    std::vector<std::pair<int32_t, uint64_t>> vehicle_bar;   // (slot, ability)
    uint32_t spawn_delay_ms = 10000;
    double spawn_z_offset_cm = 96;
    std::optional<BoatRider> rider;
    std::string ride_input_state;          // "IndividualToOwner" or "Public"
    bool has_climb_splines = false;
    double water_shape_half_height_cm = 0; // WaterShape.BoxExtent.Z; FindWaterDepth traces 2 * this
    double max_docking_depth_cm = 0;       // ABaseNavalVehicle::MaxDockingDepth
    std::vector<BoatAttachment> attachments;
    std::vector<std::pair<std::string, uint64_t>> exports;   // component name, offset from the actor
    std::string source;
    bool has_slot(uint8_t slot) const;
};

/// The Rowboat: an item that deploys a boat (ItemActivation_Deploy_Rowboat,
/// CastSummonDeployable), no stabled row of its own.
struct Rowboat {
    uint64_t item_id = 0;
    std::string name, display_name;
    uint64_t activation_id = 0;
    bool disabled_in_combat = true;
    uint64_t deploy_ability = 0, desummon_ability = 0;
    uint64_t deployable_id = 0;
    std::string deployable_class_path;
    double lifespan_s = 120;
    double required_water_depth_cm = 0;
    std::string class_path;
    std::map<std::string, double> stats;
    std::vector<double> durability_by_rarity;
    double durability_loss_per_use = 1;
    bool repairable = false;
    std::vector<uint64_t> records_to_load;
    std::vector<std::pair<int32_t, uint64_t>> vehicle_bar;
    uint32_t spawn_delay_ms = 470;
    double spawn_z_offset_cm = 96;
    std::array<double, 3> scale{1, 1, 1};
    std::optional<BoatRider> rider;
    std::string ride_input_state;
    std::vector<std::pair<std::string, uint64_t>> exports;
};

/// A deployable record (t91): what 286 offers for a preview, and its rules.
struct Deployable {
    uint64_t id = 0;
    std::string name, class_path, type, restriction;
    double radius_cm = 0, water_depth_cm = 0;
    double lifespan_s = 0;                 // 0: none
    std::array<int32_t, 2> cylinder{};
    int32_t rotation_steps = 0;
    double distance_offset_cm = 0;
};

struct Harbor {
    std::string node;                      // the node record's name
    uint64_t node_id = 0;
    std::string display;
    std::array<double, 3> center_cm{};
    std::optional<std::array<double, 3>> harbor_master_cm;
    std::string layout;
    double turn_in_radius_cm = 0;
    std::vector<std::string> accepts;
    bool takes_boats() const;
};

struct ShipPart {
    uint64_t item_id = 0;
    std::string name, display_name;
    uint8_t slot = 0;
    std::map<std::string, std::pair<double, double>> stats;
    std::string component;                 // its equipable component record, "Name:t111"
};

struct FishTank {
    uint64_t id = 0;
    std::string name;
    uint32_t max_fish = 0;
    uint32_t allowed_sizes_mask = 0;       // EFishSize bits: Small 2, Medium 4, Large 8
    std::string class_path;
};

/// The ids the boat code names (design/boats.json "abilities", "effects",
/// "action_responses", "stats").
struct BoatIds {
    uint64_t deploy_vehicle = 0, desummon_vehicle = 0, dock = 0, drop_anchor = 0, raise_anchor = 0, turn_in = 0,
             recovery = 0, dismount_grounded = 0;
    double deploy_cast_seconds = 3.0, desummon_cast_seconds = 3.0;
    uint64_t anchored_effect = 0;
    uint64_t harbor_master_window = 0, reset_ships = 0, dock_response = 0, turn_in_response = 0,
             recovery_response = 0;
    std::map<std::string, uint64_t> stats; // stat name -> stat record id
    uint64_t stat(std::string_view name) const;
};

class BoatCatalog {
public:
    static BoatCatalog from_json(const nlohmann::json& document);
    /// The file, or an empty catalog when it is missing; throws on a file that
    /// cannot be read as the schema above.
    static BoatCatalog load(const std::filesystem::path& path);

    bool empty() const { return vessels_.empty() && !rowboat_; }
    const BoatIds& ids() const { return ids_; }
    const std::vector<Vessel>& vessels() const { return vessels_; }
    const Vessel* vessel(uint64_t template_id) const;
    const Vessel* vessel_by_class(std::string_view class_path) const;
    const Vessel* vessel_by_deed(uint64_t item_id) const;
    /// "corsair", "Corsair", "caravel": a vessel by its template name, case-blind.
    const Vessel* vessel_named(std::string_view name) const;
    const std::optional<Rowboat>& rowboat() const { return rowboat_; }
    bool is_rowboat(uint64_t item_id) const { return rowboat_ && rowboat_->item_id == item_id; }
    const Deployable* deployable(uint64_t id) const;
    const std::vector<Harbor>& harbors() const { return harbors_; }
    const Harbor* harbor(uint64_t node_id) const;
    /// A harbour by a word of its display or node name ("breezewater",
    /// "trading post"), case-blind; the first that matches.
    const Harbor* harbor_named(std::string_view word) const;
    /// The boat harbour whose center is nearest `at` and within its own
    /// turn-in radius plus `slack_cm`; nothing when none is.
    const Harbor* harbor_near(const std::array<double, 3>& at, double slack_cm = 0) const;
    /// The boat harbour whose Harbor Master stands within `reach_cm` of `at`.
    const Harbor* harbor_of_master(const std::array<double, 3>& at, double reach_cm) const;
    const ShipPart* part(uint64_t item_id) const;
    /// The fish tank record an Auxiliary part's component names; nothing for
    /// any other part.
    const FishTank* fish_tank_of_part(uint64_t item_id) const;
    /// True when an Auxiliary part's equipable component record is a naval potion launcher.
    bool is_potion_launcher_part(uint64_t item_id) const;
    const std::vector<FishTank>& fish_tanks() const { return fish_tanks_; }
    double vehicle_recovery_range_cm() const { return recovery_range_cm_; }
    std::string summary() const;

private:
    BoatIds ids_;
    std::vector<Vessel> vessels_;
    std::optional<Rowboat> rowboat_;
    std::vector<Deployable> deployables_;
    std::vector<Harbor> harbors_;
    std::vector<ShipPart> parts_;
    std::vector<FishTank> fish_tanks_;
    double recovery_range_cm_ = 0;
};

}  // namespace aoc::world::boats
