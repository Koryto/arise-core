#pragma once
// ============================================================================
//  features/caravans/wire/caravan_turn_in_codec.h
//
//  The wagon's Vehicle_TurnIn button on the wire (docs/caravans.md M7.6 "Turn In", docs/caravans-turn-in.md section A, docs/caravans-rpcs.md 3.11). The retail flow is L__Turn_in_Caravan
//  (pcaps/Lance Bulk Pcap Feb 5.zip, transport_caravans/Turn in Caravan/Carvan Wagon TURN IN.pcap: the wagon 808648 on channel 38, its AbilityComponent 808660, its interactable 808666 and its
//  CaravanVehicleComponent 808670; the player's controller on channel 3, its pawn 809648 on channel 14, OwnerInfo 809656 and InteractInfo 809676), cut into design generator*.json
//  (extract_blocks.py). In the order the client sees it, each block read to its last bit by design generator and written again here bit for bit (test_caravan_turn_in_codec):
//
//    C>S  AbilityComponent 28 ServerTriggerAbility(Vehicle_TurnIn) + 22 RequestHitVerification_Server      pkt38    238 + 471 parameter bits (the Collect Cargo captures' own shapes)
//    S>C  controller 282 ClientShowStabledVehicleTurnInToast(Caravan_Basic)                                 pkt46    [1][i64 the vehicle's record]: 65 parameter bits           (StabledVehicleCodec::turn_in_toast)
//    S>C  the wagon: bIsTurningIn (h137) true                                                               pkt46    [0][SIP 137][1][SIP 0], 26 bits             (VehicleState::turning_in, `turning_in`)
//    S>C  the wagon's interactable: CurrentInputStates, every input Busy                                    pkt46    h1, h5, h11, h13 := 0, 89 bits                          (`inputs`, `all_busy`)
//           ... 11.865689 s after the toast, in ONE packet (pkt793):
//    S>C  controller 45 ClientRestart + 50 ClientSetCameraMode + the controller attached to its own pawn, the wagon released (`CaravanRideCodec::handed_back_in_place`, RiderPtr null), the interactable's
//         ride guids set again to the owner (`ride_guids`), UCaravanVehicleComponent's FadeStart (`fade_start`), the rider's unseat on its pawn (no h64/h65), MountPtr null and the stat arrays' removals
//    C>S  73 ServerAcknowledgePossession + 791 ServerRequestClientLoad (the ordinary possession pipeline answers them; the reload bodies of turnin_reload_lance are theirs)
//           ... 161.6 ms after the set-down (pkt830):
//    S>C  the pawn's OwnerInfo: NodeStabledVehicleStorageCache (h72) with the node and the vehicle's container, ActiveStabledVehicleStorage (h75-80) cleared -- 737 bits   (`owner_info_properties`)
//    S>C  the NEW container created on the pawn (CaravanCargoCodec::container_creation, 192 bits), the old active container DESTROYed under its whole NetGUID (ResourceStorageReplicationCodec::destroy_block)
//    S>C  controller 236 ClientReceiveStorageEvent: the Add of the crate into the new container, instigator zero, no toast (CaravanCargoCodec::added) -- and the client's 177 / the 108 (storage_payload)
//           ... 10.017434 s after the set-down:
//    S>C  the wagon's channel closes and, in the same packet, the pawn's InteractInfo SpawnedVehicle (h12) is cleared (CaravanDeployCodec::spawned_vehicle_cleared); 65.9 ms later the 370 (RequestVehicleInventoryClose)
//
//  WHAT THE SCHEDULE IS. The three numbers below are the capture's, measured between packets of the same direction so that the network cancels (turnin_clock_lance.json carries each block's arrival time,
//  tools/test_caravan_fixtures.py holds them). The design data's own durations -- TurnInDelay 11000, FadeStartDelay 5000, FadeDuration 3000 ms (docs/caravans-rules.md section 5) -- are NOT what the
//  capture measures: the set-down is 11.866 s after the toast (the trigger is 11.972 s before it), not 11.0, and the close is 10.017 s after it, not 5 + 3 + a margin. Only the 5 s is exact: FadeStart, a double
//  on the WORLD clock (the game state's own, channel 12 handle 23: it reads 421419.48597621545 in the packet of the set-down, and FadeStart in that packet 421424.48597621545), is that clock plus FadeStartDelay.
//
//  What no capture holds: what an observer's client is sent (the fixtures are the owner's), a refusal, an abandoned turn-in, the boats' flow (the same 282, redac's lane).
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/owner_info_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class CaravanTurnInCodec {
public:
    /// The ability: Vehicle_TurnIn, 0x5429e82c883e0000 (design/ability-definitions.json:35474; slot 5 of the vehicle bar, CaravanOpenCodec::kAbilities[4]) -- the trigger's and the hit verification's
    /// ability in L__Turn_in pkt38. No cooldown, no cast time, no hold (the definition has none); its activation requirement is the client's own `VehicleMayTurnIn(GetOwner())`.
    static constexpr uint64_t kAbility = 0x5429e82c883e0000ULL;

    /// The controller's 282, `ClientShowStabledVehicleTurnInToast(int64 StabledVehicleRecordGuid)` (GameSystemsPlugin_functions.cpp:34614), is StabledVehicleCodec's: its field
    /// (kClientShowStabledVehicleTurnInToast) and its writer (turn_in_toast). Its one parameter is the vehicle's TEMPLATE record -- Caravan_Basic, 0x5429e4f1fd0e05c0 in the capture --
    /// and test_caravan_turn_in_codec writes it again bit for bit.

    // ---- the schedule, measured ----

    /// The set-down comes this long after the toast: pkt793 at 12567.941 ms less pkt46 at 702.252 ms (both are the server's sends). The trigger (pkt38, 595.869 ms) is 11.972072 s before it.
    static constexpr double kSetDownAfterToastSeconds = 11.865689;
    /// The wagon's channel closes this long after the set-down: pkt1465 at 22585.375 ms less pkt793.
    static constexpr double kCloseAfterSetDownSeconds = 10.017434;
    /// FadeStart is the world clock at the set-down plus this, to the last digit of the double: 421424.48597621545 less 421419.48597621545 (pkt793's own game-state clock), FadeStartDelay.
    static constexpr double kFadeStartDelaySeconds = 5.0;

    // ---- the wagon ----

    /// bIsTurningIn (h137) on the wagon's actor: the 26-bit block of pkt46 for `true`.
    static BunchWriter turning_in(bool turning);

    /// The four inputs of the wagon's interactable (InteractionInputData[i]; the cargo input is 0 and the ride is 2) in the states a turn-in changes: `CurrentInputStates[0].Current` (h1),
    /// `[1].Current` (h5), `[2].Cached` (h11) and `[3].Current` (h13), as EInteractionPointPermissionStates (0 Busy, 1 Public, 2 Individual: client type layout), four bits each.
    /// pkt46's block is every one of them Busy (`all_busy`, 89 bits). The ride's own CURRENT state ([2].Current, h9) is Busy already while somebody drives, and the set-down leaves it so: the vehicle is never offered again.
    /// `cargo_cached` (h3, `[0].Cached`) and `ride_guids` (h10, `[2].Current.StateGuids`) are the two handles a kill's block has between those four and the turn-in's has not: the death tick sets them in the SAME block, in handle
    /// order 1, 3, 5, 10, 11, 13 (kill_death_lance_pkt321 `wagon_interactable`, 293 bits; docs/caravans-kill.md section 4.2). Unset, a handle is not written, which is every turn-in block.
    struct Inputs {
        uint8_t cargo = 0, second = 0, ride_cached = 0, fourth = 0;
        std::optional<uint8_t> cargo_cached = std::nullopt;
        std::optional<std::array<uint32_t, 4>> ride_guids = std::nullopt;
    };
    /// The property stream of `inputs`, the lead bit to the closing zero handle, without the block's frame (CaravanDeathCodec::interactable frames it as the death tick's IC block).
    static BunchWriter inputs_properties(const Inputs& states);
    static BunchWriter inputs(const FIntrepidNetworkGUID& actor, const Inputs& states);
    static BunchWriter all_busy(const FIntrepidNetworkGUID& actor);
    /// What a turn-in that is ABANDONED puts back, the states `CaravanOpenCodec::interactable_block` and the ride give an idle owner's wagon: the cargo input Individual, the second Public, the ride's cached
    /// state Individual (CaravanRideCodec::ride_interaction leaves it so while somebody drives) and the fourth Public. A GUESS: no capture shows an abandoned turn-in.
    static BunchWriter inputs_restored(const FIntrepidNetworkGUID& actor);
    /// The ride input's CurrentGuids, `[2].Current.StateGuids` (h10), set to the owner alone: the 233-bit block of pkt793, which leaves the input's state as it is -- Busy.
    static BunchWriter ride_guids(const FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner);

    /// UCaravanVehicleComponent's FadeStart (h13, a double; the actor + 22): the world-clock second at which the wagon starts to fade -- the set-down's clock plus `kFadeStartDelaySeconds`. 81 bits as a block of the
    /// dynamic sub-object (its class named in the header, as every block of a component the open did not export by name is).
    static constexpr uint64_t kFadeStart = 13;
    static BunchWriter fade_start(const FIntrepidNetworkGUID& actor, double world_seconds);

    // ---- the owner's pawn ----

    /// The properties of the pawn's OwnerInfo block of pkt830, in the one stream: NodeStabledVehicleStorageCache (h72: `node`, and the container of each vehicle of `containers`, OwnerInfoCodec::stabled_cache_properties')
    /// and -- when `clear_active` -- ActiveStabledVehicleStorage (h75-80) cleared (CaravanCargoCodec::active_storage_properties of nothing), 737 bits with one container. The two writers are the codecs' own; this only
    /// joins their streams (the first's closing SIP 0 and the second's lead bit are dropped).
    static BunchWriter owner_info_properties(uint64_t node, const std::vector<OwnerInfoCodec::StabledContainer>& containers, bool clear_active);
};

}  // namespace aoc::protocol::emit
