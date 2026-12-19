#pragma once
// ============================================================================
//  protocol/emit/boats/fish_tank_codec.h
//
//  A Corsair's fish holding tank (docs/boats.md 5.9):
//
//    S>C 203 ClientOpenSportFishingStorageMenu(AFishHoldingTank*, FItemStorageData):
//        [1][128 tank][1][FItemStorageData] -- FItemStorageData as
//        ItemStorageCodec::parameters writes it (name empty, Weight 0,
//        MaximumItems, no fountain, drops 0, six f64 impulses 0, no angular,
//        [u16 n] slots, Dimension as doubles, no matrix) but for one thing:
//        an empty slot's SlotIndex is written 0, both of retail's empty
//        slots carry 0 (tank_203_open_empty_pkt183, tank_203_open_one_fish_pkt506).
//    S>C on the tank's own channel: its actor RPC MulticastUpdateFishStorage
//        (FItemStorageData), field 90 written against the tank's bound 91
//        (ABaseCharacter's 84 fields, ABaseVehicle's four, AFishHoldingTank's
//        HoldingTankGuid and FishVisualData, then this), [SIP bits][1][data]
//        (tank_multicast_storage_pkt261, 2414 bits).
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"

#include <cstdint>
#include <map>

namespace aoc::protocol::emit {

class FishTankCodec {
public:
    static constexpr uint32_t kClientOpenSportFishingStorageMenu = 203;
    static constexpr uint32_t kMulticastUpdateFishStorage = 90;
    static constexpr uint32_t kTankFields = 91;

    struct Storage {
        uint32_t capacity = 2;                 // MaximumItems, and the slot count
        std::map<uint32_t, PlainItemWireState> slots;
        double width = 3.0, height = 1.0;      // Dimension (retail's Medium tank: 3 x 1)
    };

    /// FItemStorageData, flattened, with the tank's empty-slot rule.
    static BunchWriter storage_data(const Storage& storage);
    /// 203's parameters.
    static BunchWriter open_menu(const FIntrepidNetworkGUID& tank, const Storage& storage);
    /// MulticastUpdateFishStorage's parameters ([1][data]).
    static BunchWriter multicast_parameters(const Storage& storage);
    /// The whole content block on the tank's channel: [0 RPC][1 the actor]
    /// [SIP bits][field 90 in SerializeInt(91)][SIP parameter bits][parameters].
    static BunchWriter multicast_block(const Storage& storage);
    /// Its payload alone, as the fixture holds it: [field][SIP bits][parameters].
    static BunchWriter multicast_fields(const Storage& storage);
};

}  // namespace aoc::protocol::emit
