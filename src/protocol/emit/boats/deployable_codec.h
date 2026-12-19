#pragma once
// ============================================================================
//  protocol/emit/boats/deployable_codec.h
//
//  A deployable's preview, its placement and the actor that stands there
//  (docs/boats.md 5.2, 5.10): a ship's deed and the Rowboat both go through
//  it.
//
//    S>C 286 ClientSpawnDeployableActor(FClientSpawnDeployableData) -- the
//        struct is natively serialized (the SDK shows 0x90 bytes of padding);
//        905 bits on both captures (deploy_286_spawn_deployable_corsair_pkt1986,
//        row_286_spawn_deployable_pkt65):
//          [1][i64 DeployableRecordId][f64 x4 FQuat X,Y,Z,W][f64 x3 Translation]
//          [f64 x3 Scale3D][i32 1][FGuid item][i32 Quantity][u8 EItemLocation]
//    C>S 735 ServerPlaceDeployable(FTransform, FDeployableComponentData),
//        decoded to the last leaf (deploy_735_place_pkt2077, 4265 bits); this
//        reads the target, the record, the character and the DeployedTransform.
//    S>C 136 ClientCleanUpClientDeployPreview(EDeployableStatus): Success is
//        the default and is not written ([0], deploy_136_cleanup_pkt2080);
//        another status is [1][5 bits] (EDeployableStatus_MAX 21).
//    The deployable actor's own properties (ADeployableActor: 19
//        bShouldEnableDeploymentZone, 20 OwnerName, 21..24 OwnerGuid, 25
//        ActivationTime, 26 DeployLifetime; deploy_open_deployable_caravel_pkt2082,
//        row_open_deployable_pkt517).
//    The Deploy_Vehicle trigger's TargetTransforms[0] (row_trigger_deploy_pkt204):
//        FQuat X,Y,Z then the translation and the scale, as doubles.
// ============================================================================
#include "protocol/emit/bunch_writer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::protocol::emit {

class DeployableCodec {
public:
    static constexpr uint32_t kClientSpawnDeployableActor = 286;
    static constexpr uint32_t kServerPlaceDeployable = 735;
    static constexpr uint32_t kClientCleanUpClientDeployPreview = 136;
    static constexpr int kStatusBits = 5;          // EDeployableStatus_MAX 21
    // Pawn 151 APlayerCharacter::ServerCancelDeployFromItem(const
    // EItemActivationAction&): the client's cancel of a preview (SDK; never
    // captured -- docs/boats.md 4.2). EItemActivationAction_MAX 23: 5 bits.
    static constexpr uint32_t kServerCancelDeployFromItem = 151;
    static constexpr int kItemActivationBits = 5;
    static constexpr uint8_t kCastDeployable = 7, kCastSummonDeployable = 8;   // EItemActivationAction

    // EDeployableStatus.
    static constexpr uint8_t kSuccess = 0, kGeneralError = 2, kTooFarError = 3, kFailedToDeploy = 5,
                             kLaunchingFromIncorrectNodeError = 8, kNotInBoundRadius = 15,
                             kNoDeployingCaravanError = 17;
    // EItemLocation.
    static constexpr uint8_t kBackpack = 3;

    using Guid = std::array<uint32_t, 4>;

    /// A yaw-only rotation as the FQuat 286 carries: (0, 0, sin(yaw/2), cos(yaw/2)).
    static std::array<double, 4> yaw_quat(double yaw_deg);
    /// The yaw of a quaternion's (X, Y, Z) with W derived, as FQuat
    /// NetSerialize leaves it: 2 * atan2(Z, W).
    static double quat_yaw(double x, double y, double z);

    /// 286's parameters. `kind` is the constant 1 both captures carry
    /// (EDeployableType Caravan, an INFERRED reading of it).
    static BunchWriter spawn_deployable(uint64_t record, const std::array<double, 4>& quat,
                                        const std::array<double, 3>& location, const std::array<double, 3>& scale,
                                        const Guid& item, int32_t quantity = 1, uint8_t location_kind = kBackpack,
                                        int32_t kind = 1);

    struct Transform {
        std::array<double, 3> location{};
        double yaw = 0;
        std::array<double, 3> scale{1, 1, 1};
    };
    struct Placement {
        Transform target;                  // where the marker was put
        bool has_data = false;
        uint64_t record = 0;               // DeployableRecordGuid
        Guid character{};                  // CharacterGuid
        Transform deployed;                // DeployedTransform: where the ship rises
    };
    /// 735's parameters, from `pos` up to the absolute bit `end`; nothing when
    /// the target was not written or the payload is short.
    static std::optional<Placement> read_place(const uint8_t* data, size_t end, size_t pos);

    /// 136's parameter.
    static BunchWriter cleanup_preview(uint8_t status);

    /// Pawn 151's parameter, from `pos` up to the absolute bit `end`: the
    /// EItemActivationAction, 0 (Noop) when not written, by the RPC
    /// parameter rule (`[1][5 bits]`, docs/rpc-parameter-wire.md); nothing
    /// when the payload is short.
    static std::optional<uint8_t> read_cancel(const uint8_t* data, size_t end, size_t pos);
    /// Pawn 151's parameter read whole: the action when [pos, end) reads as a cancel and needed every bit of it;
    /// nothing for zero bits, a payload that does not read, or bits to spare after a parameter that did. The forms
    /// are the RPC parameter rule's (docs/rpc-parameter-wire.md:11-13 and :19-20): `[0]`, the default Noop left
    /// unwritten (one bit), and `[1][5 bits]` (kItemActivationBits; six). It is exact when the reader stops at `end`
    /// (RpcParameterReader::position(), as the other exact parameter readers check). Both deploy items' previews
    /// take it (CaravanDeploy::cancel_from_wire, FreeholdPlanting::cancel_from_wire): a malformed 151 must not cancel
    /// a valid preview (docs/caravans.md, "A malformed pawn 151 no longer cancels a valid preview").
    static std::optional<uint8_t> read_cancel_exact(const uint8_t* data, size_t end, size_t pos);

    struct ActorState {
        std::string owner_name;
        Guid owner{};
        float activation_time = 0;         // ActivationTime, the synchronized clock floored
        std::optional<float> lifetime;     // DeployLifetime (the Rowboat's 120)
        bool enable_zone = false;          // bShouldEnableDeploymentZone (the Corsair's)
        // ReplicatedMovement, the Rowboat deployable's: whole centimetres,
        // a byte of yaw.
        std::optional<std::array<double, 3>> movement;
        double movement_yaw = 0;
    };
    /// The deployable actor's property stream: what build_class_payload takes
    /// as `state` (it writes the [1][1][SIP] in front).
    static BunchWriter actor_state(const ActorState& state);

    /// TargetTransforms[0] of a ServerTriggerAbility: found by its scale
    /// (three doubles of 1.0) as AbilityTriggerCodec::aim_at finds the
    /// location, the yaw from the FQuat's Z 192 bits before the location.
    static std::optional<Transform> trigger_transform(const uint8_t* data, size_t data_len, size_t payload_start,
                                                      size_t payload_bits);
};

}  // namespace aoc::protocol::emit
