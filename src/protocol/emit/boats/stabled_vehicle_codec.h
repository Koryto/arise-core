#pragma once
// ============================================================================
//  protocol/emit/boats/stabled_vehicle_codec.h
//
//  The Harbor Master's window past its opening (docs/boats.md 5.1). 283 and
//  510 themselves are protocol/emit/stabled_vehicle_window_codec.h's (the
//  harbours lane's); this is the list, the launch and what the window does
//  besides:
//
//    S>C 235 ClientReceiveStabledVehiclesFromFetch(TArray<FStabledVehicleClientData>,
//            bool bHasActive) -- hm_235_vehicle_list_pkt279, 10233 bits:
//        [1][u16 count] per vehicle (flattened):
//          [FGuid StabledVehicleGuid: 4 x u32]
//          [u16 components] per FCaravanComponentInstance:
//            [7 EEquipSlot][FItemInstance, native NetSerialize][1 bIsBaseComponent]
//          [i64 StabledNode][i64 BaseCaravanRecordId][4 EAoCCaravanState]
//          [2 EAoCStabledVehicleType][1 bIsEmpty]
//        [1 bHasActive]   (a bool: no written bit)
//    C>S pawn 157 ServerFetchStabledVehicleInventoriesAtNode(int64): [1][i64]
//    C>S 700 ServerLaunchStabledVehicle(FGuid, EAoCStabledVehicleType):
//        [1][4 x u32][1][2 bits] = 132 bits (launch_700_pkt404)
//    C>S 752 ServerPurchaseStabledVehicle(int64, EAoCStabledVehicleType):
//        INFERRED (never captured): 510's twin, [1][i64][1][2 bits]
//    C>S 695 ServerInstallStabledVehicleComponent(FGuid, FGuid, EEquipSlot):
//        INFERRED: [1][4 x u32][1][4 x u32][1][7 bits]
//    S>C 217 ClientReceiveCaravanComponentInstallationResponse(FGuid, FVector2D, bool bSuccess), NetReliable:
//        the caravan's refusal is [1][4 x u32][0 InventoryDim skipped][0 bSuccess] = 131 bits (caravan_install_refusal)
//    S>C 282 ClientShowStabledVehicleTurnInToast(int64): [1][i64 the vehicle's template record], 65 parameter bits (the caravan turn-in capture,
//        pkt46: caravan_turn_in_codec.h); the boats' use of it is INFERRED
//    S>C controller handle 24 CaravanLaunchNode (int64, RepNotify):
//        [0][SIP 24][i64][SIP 0] = 81 bits (launch_ctrl_launch_node_pkt410;
//        0 at a Rowboat's deploy, row_ctrl_launch_node_clear_pkt515)
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class StabledVehicleCodec {
public:
    // AAoCPlayerController's field indices (net/rpc/net_function_table.inc,
    // held against NetFunctionTable in test_boat_codecs).
    static constexpr uint32_t kClientReceiveStabledVehiclesFromFetch = 235;
    static constexpr uint32_t kServerPurchaseStabledVehicle = 752;
    static constexpr uint32_t kServerLaunchStabledVehicle = 700;
    static constexpr uint32_t kServerInstallStabledVehicleComponent = 695;
    // net_function_table.inc:190; GameSystemsPlugin_parameters.hpp:10232-10238 (FGuid caravan, FVector2D InventoryDim, bool bSuccess).
    static constexpr uint32_t kClientReceiveCaravanComponentInstallationResponse = 217;
    static constexpr uint32_t kServerTryRecoverVehicle = 991;
    static constexpr uint32_t kClientShowStabledVehicleTurnInToast = 282;
    static constexpr uint32_t kClientSpawnDeployRadiusActor = 287;
    static constexpr uint32_t kClientDesummonVehicle = 146;
    /// The pawn's (APlayerCharacter base 84 + 73).
    static constexpr uint32_t kServerFetchStabledVehicleInventoriesAtNode = 157;
    /// AAoCPlayerController's CaravanLaunchNode, a replicated int64.
    static constexpr uint64_t kCaravanLaunchNode = 24;

    static constexpr int kStateBits = 4;   // EAoCCaravanState_MAX 8
    static constexpr int kTypeBits = 2;    // EAoCStabledVehicleType_MAX 3
    static constexpr int kSlotBits = 7;    // EEquipSlot_MAX 84
    static constexpr uint8_t kBoat = 2;

    using Guid = std::array<uint32_t, 4>;

    struct Component {
        uint8_t slot = 0;
        PlainItemWireState item;
        bool base = false;
    };
    struct Vehicle {
        Guid guid{};
        std::vector<Component> components;
        uint64_t stabled_node = 0;
        uint64_t base_record = 0;          // the vessel template
        uint8_t state = 1;                 // Stabled
        uint8_t type = kBoat;
        bool empty = false;
    };

    /// 235's parameters.
    static BunchWriter vehicle_list(const std::vector<Vehicle>& vehicles, bool has_active);

    struct Launch {
        Guid guid{};
        uint8_t type = 0;
    };
    /// 700's parameters, from `pos` up to the absolute bit `end`; nothing when
    /// the vehicle was not written or the payload is short.
    static std::optional<Launch> read_launch(const uint8_t* data, size_t end, size_t pos);

    struct Purchase {
        uint64_t record = 0;
        uint8_t type = 0;
    };
    /// 752's (INFERRED layout).
    static std::optional<Purchase> read_purchase(const uint8_t* data, size_t end, size_t pos);

    /// 157's node.
    static std::optional<uint64_t> read_fetch_inventories(const uint8_t* data, size_t end, size_t pos);

    struct Install {
        Guid vehicle{};
        Guid item{};
        uint8_t slot = 0;
    };
    /// 695's (INFERRED layout).
    static std::optional<Install> read_install(const uint8_t* data, size_t end, size_t pos);

    /// 217's parameters for a refused install (bSuccess false) on `caravan`: [1][4 x u32][0][0], 131 bits. InventoryDim is skipped (0 = default, the RPC parameter reader
    /// protocol-ref, rpc_parameters.h) and a bool is one value bit. The client's _Implementation (protocol-ref) does not read the guid or the dimension on the false path: it
    /// broadcasts UIDelegates+0x11d8, whose UCaravanMenu handler (protocol-ref) clears VehicleDetails' BusyOverlay and opens the error modal.
    static BunchWriter caravan_install_refusal(const Guid& caravan);
    /// 217's parameters for any install's answer: [1][4 x u32 vehicle][0 InventoryDim skipped, or 1 + 2 x f64][bSuccess]. The menu raises its BusyOverlay before the
    /// 695 and only 217 takes it down (docs/caravans-master.md A.9), so a ship's install is answered with it as well (#1045). On bSuccess true, protocol-ref broadcasts
    /// UIDelegates+0x11c0(caravan, InventoryDim): UCaravanMenu::HandleCaravanComponentInstalled (protocol-ref) clears BusyOverlay and triggers 510, while UCaravanVendor
    /// (protocol-ref) resizes its crate grid when InventoryDim is non-zero. A ship leaves InventoryDim at default (0, 0 -> skipped).
    static BunchWriter install_response(const Guid& vehicle, bool success, uint16_t dim_width = 0, uint16_t dim_height = 0);

    /// 282's parameter.
    static BunchWriter turn_in_toast(uint64_t record);

    /// The controller's CaravanLaunchNode as one rep-layout block for channel
    /// 3: [1 rep][1 the actor][SIP bits][0][SIP 24][i64][SIP 0].
    static BunchWriter launch_node_properties(uint64_t node);
    static BunchWriter launch_node_block(uint64_t node);
};

}  // namespace aoc::protocol::emit
