#pragma once
// ============================================================================
//  protocol/emit/boats/ship_open_codec.h
//
//  The blocks a boat's actors carry (docs/boats.md 5.2-5.9), each rebuilt bit
//  for bit from its values against design generator (test_boat_codecs):
//
//    the ship's own properties in its open (deploy_open_corsair_pkt2669 block 0,
//      row_open_rowboat_pkt555 block 0): AuthServerIDReplicated, ReplicatedMovement
//      (a Character's: hundredths of a centimetre, a byte of yaw), RemoteRole 1,
//      Role 4, Instigator itself, [31 the transform time], 33
//      ReplicatedMovementMode, [68 bIsSwimmingAtTop], and ABaseVehicle's
//      VehicleOwnersGuid 75..78 (the Corsair) or ItemInstanceGuid 71..74 (the
//      Rowboat);
//    an attachment's (the fish tanks', the radar's): attached to the ship's
//      CharacterMesh0 at the "Hull" socket, BasedMovement on it, and a tank's
//      HoldingTankGuid 80..83;
//    BaseCharacterInfo, CombatInfo, the InteractableComponents (any point, any
//      input state), a scene component's attachment, a component's attached
//      actor (h18), StabledVehicleComponent bound and empty;
//    the custom deltas on a boat's components, whose lead bit is 1 where the
//      pawn's is 0: the AbilityComponent's cooldown array (field 3, bound 31),
//      the StatsComponent's stat rows (fields 3/6) and CurrentEffects (field
//      11, bound 23), the InteractableComponent's two state maps (9, 10,
//      bound 20);
//    the ride input while someone is on it (h3 InputEffectStatuses, h15 Busy),
//      and the ship docked (bDocked 80).
// ============================================================================
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

class ShipOpenCodec {
public:
    using Guid = std::array<uint32_t, 4>;

    // ABaseCharacter / ABaseVehicle / ARadarStation handles (design generator;
    // corsair_ship_entering_radar.pcap pkt295/pkt908/pkt1609 for ARadarStation::bIsOperated).
    static constexpr uint64_t kItemInstanceGuid = 71, kVehicleOwnersGuid = 75, kDocked = 80, kHoldingTankGuid = 80,
                              kRadarOperated = 80;
    // EMovementMode as the ships carry it: Swimming 4 (the Corsair), Flying
    // 3 (the Rowboat, retail's), None 0 (docked).
    static constexpr uint8_t kMoveSwimming = 4, kMoveRowboat = 3, kMoveNone = 0;
    // The bounds a custom delta's field index is written against.
    static constexpr uint32_t kAbilityFields = 31, kStatsFields = 23, kInteractableFields = 20;
    static constexpr uint32_t kCooldowns = 3, kOwnerStats = 3, kEveryoneStats = 6, kCurrentEffects = 11;
    static constexpr uint32_t kVisibleStateMap = 9, kGameplayStateMap = 10;

    // ---- the actors' own properties ------------------------------------------
    struct ShipActor {
        FIntrepidNetworkGUID actor;            // Instigator: itself
        std::array<double, 3> location{};
        double yaw = 0;
        uint8_t movement_mode = kMoveSwimming;
        std::optional<bool> swimming_at_top;   // the Corsair's 1
        std::optional<float> transform_time;   // the Rowboat's h31
        uint64_t guid_handle = kVehicleOwnersGuid;
        Guid guid{};                           // the owner's (Corsair) or the item's (Rowboat)
    };
    static BunchWriter ship_actor_state(const ShipActor& ship);

    struct AttachedActor {
        FIntrepidNetworkGUID ship;             // AttachParent, Owner, Instigator
        FIntrepidNetworkGUID mesh;             // AttachComponent, BasedMovement.MovementBase
        std::string socket = "Hull";
        std::array<double, 3> offset_cm{};
        double yaw = 0;
        std::optional<Guid> holding_tank;      // AFishHoldingTank::HoldingTankGuid
    };
    static BunchWriter attached_actor_state(const AttachedActor& attached);

    /// The ship handed to its helmsman's connection, or back with null
    /// references (board_ship_driven_corsair_pkt3000, 468 bits): retail's
    /// AuthServerIDReplicated 0 first, then MountLinkCodec::driven_by's
    /// RemoteRole, Owner (the controller), PlayerState and Controller. When
    /// `radar_operated` is set, also writes ARadarStation::bIsOperated
    /// (handle 80, corsair_ship_entering_radar.pcap pkt295/pkt908/pkt1609,
    /// 477 property bits / 495 block bits). The whole actor block
    /// ([1 rep layout][1 the actor][SIP bits][stream]).
    static BunchWriter driven_by(uint8_t remote_role, const FIntrepidNetworkGUID& controller,
                                 const FIntrepidNetworkGUID& player_state,
                                 std::optional<bool> radar_operated = std::nullopt);

    /// The ship at its dock (dock_ship_docked_pkt364): nobody's, standing,
    /// bDocked.
    static BunchWriter docked_state(const std::array<double, 3>& location, double yaw, float transform_time);

    // ---- component blocks ------------------------------------------------------
    /// BaseCharacterInfo: CharacterGuid 3..6, CharacterName 8 (the Corsair's
    /// "<owner>'s Corsair"; empty: not sent), CreatureOwnerName 9, ServerId 12.
    static BunchWriter character_info(const FIntrepidNetworkGUID& component, const Guid& guid,
                                      const std::string& name, const std::string& owner_name, uint32_t server_id);
    /// CombatInfo: bIsDead 0 and, when non-zero, the AlignmentContextRecordGuid.
    static BunchWriter combat_info(const FIntrepidNetworkGUID& component, uint64_t alignment_context);

    /// One InteractionInputData element's leaves, those that are sent.
    struct InteractionPoint {
        uint16_t element = 0;
        std::string icon_package, icon_asset;      // leaves 1, 2
        uint64_t definition = 0;                   // 6 PlayerInteractDefinition.Guid
        std::optional<bool> can_attach;            // 13
        std::string socket;                        // 14
        std::optional<FIntrepidNetworkGUID> animation;   // 17 AttachmentAnimation
        std::string detach_socket;                 // 18
        std::optional<bool> realign_camera;        // 19
        std::optional<bool> custom_ui;             // 20
        std::optional<double> rotation_yaw;        // 23 Rotation
        std::optional<double> interaction_rotation_yaw;   // 24 InteractionRotation
        std::string fail_message_bits;             // 25 FailMessage, an FText as '0'/'1' bits
    };
    /// One CurrentInputStates element: what is written of it.
    struct InputState {
        uint16_t element = 0;
        uint8_t current = 1;                       // EInteractionPointPermissionStates: 0 Busy, 1 Public, 2 Individual
        std::optional<std::vector<Guid>> current_guids;
        std::optional<uint8_t> cached;
        std::optional<std::vector<Guid>> cached_guids;
    };
    static constexpr uint8_t kBusy = 0, kPublic = 1, kIndividual = 2;
    static BunchWriter interactable_properties(const std::vector<InteractionPoint>& points,
                                               const std::vector<InputState>& states);
    static BunchWriter interactable(const FIntrepidNetworkGUID& component, const std::vector<InteractionPoint>& points,
                                    const std::vector<InputState>& states);
    /// Every element but those named, Public: the rest of a ship's four.
    static std::vector<InputState> public_except(std::vector<InputState> named);
    /// The fish tank's FailMessage, "You don't have permission to access this
    /// Fish Holding Tank" (no full stop: 58 characters and the NUL), retail's
    /// FText with a Base history -- flags 0, the namespace, the key and the
    /// source string (deploy_open_fishtank1_pkt2701 block 7, bits 1356..2508).
    static const std::string& fish_tank_fail_message();

    /// A USceneComponent the open names: attached to `mesh` at `socket`
    /// (h3, h4) and h13 set (the climb splines, the ports).
    static BunchWriter scene_attachment(const FIntrepidNetworkGUID& component, const FIntrepidNetworkGUID& mesh,
                                        const std::string& socket);
    /// A child-actor component pointing at the actor it carries (h18):
    /// AuxiliaryComponentPort/Starboard and RadarComponent at their tank and radar.
    static BunchWriter child_actor(const FIntrepidNetworkGUID& component, const FIntrepidNetworkGUID& actor);
    /// A component bound with nothing of its own: [0 no rep layout][0
    /// subobject][guid][1 stably named][SIP 0], the 0-bit block retail binds
    /// the Rowboat's StabledVehicleComponent with (row_open_rowboat_pkt555
    /// block 8), SaddleBagCodec::bound's shape.
    static BunchWriter bound_empty(const FIntrepidNetworkGUID& component);
    /// StabledVehicleComponent RepLayout for stabled naval ships (Corsair/Caravel, deploy_open_corsair_pkt2669):
    /// h3..h6 PersistData.OwningPlayer, h7 StabledVehicleType = 2 (EAoCStabledVehicleType::Boat, 2 bits),
    /// h9 CaravanBaseGuid (template_id). Required by client UStabledVehicleComponent::CanTurnIn (protocol-ref)
    /// so Vehicle_Dock activates at every harbor (#1339). With `parts`, h10 CaravanComponents too: retail's
    /// Corsair carries its nine, its Sail among them (pkt2669 block 8, 10435 bits; #1821).
    static BunchWriter stabled_vehicle_boat(const FIntrepidNetworkGUID& component, const Guid& owner,
                                            uint64_t caravan_base,
                                            const std::vector<StabledVehicleCodec::Component>& parts = {});
    /// The same component's h10 alone, `count` parts long, with `parts` as its elements from `first` on: the nine parts
    /// pass any one bunch (10435 bits), so they follow the body in slices, a rep layout's changed elements each (INFERRED:
    /// retail sends them whole in its open, whose exports have no room for this part here; docs/boats.md 4.3).
    static BunchWriter stabled_vehicle_parts(const FIntrepidNetworkGUID& component, size_t count, size_t first,
                                             const std::vector<StabledVehicleCodec::Component>& parts);
    static void write_caravan_components(BunchWriter& properties, size_t count, size_t first,
                                         const std::vector<StabledVehicleCodec::Component>& parts);

    /// The two state maps of an input, as custom deltas: zone -> {owner:
    /// visible} (field 9) and zone -> {owner: gameplay} (field 10). Retail's
    /// ship IC sends visible false for the helm, the rest true
    /// (deploy_ship_ic_maps_pkt2841, deploy_ramp_maps_pkt2837).
    static BunchWriter ic_maps(const FIntrepidNetworkGUID& component, uint16_t zone, const Guid& owner, bool visible,
                               bool gameplay);

    /// The ride input while someone is on it (board_ic_state_corsair_pkt3000,
    /// row_ic_state_pkt177): h3 InputEffectStatuses[zone] {Status 0x08000004,
    /// bWasInteractedWith, InteractingPlayer}, h15 CurrentInputStates[zone]
    /// Busy with no guids, and (the Rowboat's) the cached guids again.
    static BunchWriter ride_input_taken(const FIntrepidNetworkGUID& component, uint16_t zone,
                                        const FIntrepidNetworkGUID& rider,
                                        const std::optional<std::vector<Guid>>& cached_guids = std::nullopt);

    // ---- custom deltas ------------------------------------------------------------
    /// One field's delta: [SerializeInt(field, bound)][SIP bits][1 lead]
    /// [u32 key][u32 base][u32 deleted][u32 changed][deleted ids][items].
    static BunchWriter delta_field(uint32_t field, uint32_t bound, uint32_t key, int32_t base,
                                   const std::vector<uint32_t>& deleted, const BunchWriter& items, uint32_t changed);
    /// The block those fields travel in: [0 custom delta][0 subobject][guid][1][SIP bits][fields].
    static BunchWriter delta_block(const FIntrepidNetworkGUID& component, const BunchWriter& fields);

    struct StatRow {
        uint32_t id = 0;
        uint64_t stat = 0;
        float value = 0;
    };
    static BunchWriter stat_rows(uint32_t field, uint32_t key, int32_t base, const std::vector<StatRow>& rows);
    /// A cooldown on the boat's AbilityComponent (field 3): item `item`,
    /// `ability`, triggered, rate 1, from `start` for `seconds`, one charge.
    static BunchWriter cooldown(uint32_t key, int32_t base, uint32_t item, uint64_t ability, double start,
                                double seconds);
    static BunchWriter cooldown_ended(uint32_t key, int32_t base, uint32_t item);
    /// An effect on the boat's StatsComponent (field 11): endless, one stack,
    /// instance and source both `guid` (the ship's CharacterGuid).
    static BunchWriter effect_added(uint32_t key, int32_t base, uint32_t item, int64_t effect_id, uint64_t record,
                                    double start, const Guid& guid);
    static BunchWriter effect_removed(uint32_t key, int32_t base, uint32_t item);
};

}  // namespace aoc::protocol::emit
