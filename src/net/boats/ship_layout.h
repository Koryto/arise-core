#pragma once
// Where a boat's parts sit, relative to its actor's NetGUID (docs/boats.md
// 4.3): retail's own offsets, read off its opens -- the Corsair
// (Summoning corsair ship in dock.pcap pkt2669), its fish tanks and radar
// (pkts 2701, 2703, 2705) and the Rowboat (aoc action mount spawn BOAT
// reference trace pkt555) -- so a fixture's block addresses map one to one.
// Every offset is even, the way the allocator hands dynamic GUIDs out
// (protocol/net_guid_allocator.h).
//
// `kMesh` and `kWaterShape` are this server's own: retail exports
// CharacterMesh0 under a hashed id and the WaterShapeComponent only at
// boarding; this server exports both in the bunch right after the open
// (net/boats/ship_open.h, `ship_extras_payloads`) at ids retail's run never
// names.
//
// One launch takes one NetGUID block (256 GUIDs, never reused) and lays its
// actors out in it at `LaunchLayout`'s offsets: the deployable, the ship, the
// two fish tanks and the radar, each with room for its parts.
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>

namespace aoc::net {

struct ShipLayout {
    // Corsair spline offsets are retail's Summoning open; their climb interactables use the next even GUID.
    // SM_Hull, SM_Wheel and SM_Rudder are BP_CorsairBase's Pawn-blocking StaticMeshComponents (hullSocket/wheelSocket/rudderSocket);
    // exporting them right after the open lets deck moves and observer MovementBase resolve them without inline-GUID drops (#1333).
    // BP_CaravelBase's two side ladders (ClimbSpline1/2, LadderInteractable1/2) take the remaining even offsets 56..62 so
    // Caravel and Corsair climb subobjects never collide in ShipClimb lookups.
    // ChildCharacterComponent spawner ports occupy 40..46: Corsair's AuxiliaryComponentPort/Starboard, RadarComponent and
    // HarpoonComponent, and Caravel's four Potion Launcher Spawner components (Auxiliary_1..4, slots 62..65).
    static constexpr uint64_t kAlignment = 4, kInteractInfo = 6, kCharacterInfo = 8, kCombatInfo = 10,
                              kAbility = 12, kStats = 14, kMesh = 16, kInteractable = 18, kStabledVehicle = 24,
                              kRampSpline1 = 28, kRampInteract1 = 30, kRampSpline2 = 32, kRampInteract2 = 34,
                              kLadderSpline1 = 36, kLadderInteract1 = 38, kAuxPort = 40,
                              kAuxStarboard = 42, kRadarComponent = 44, kAux4 = 46, kWaterShape = 48,
                              kSmHull = 50, kSmWheel = 52, kSmRudder = 54,
                              kCaravelClimbSpline1 = 56, kCaravelLadderInteract1 = 58,
                              kCaravelClimbSpline2 = 60, kCaravelLadderInteract2 = 62;
    static constexpr uint64_t kSpan = 64;
    static protocol::emit::FIntrepidNetworkGUID at(const protocol::emit::FIntrepidNetworkGUID& actor,
                                                   uint64_t offset) {
        return {actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
    }
};

/// A fish tank's, radar station's or potion launcher's parts (pkts 2701, 2703,
/// 2705; BP_PotionLauncherBase), and a tank's StorageComponent (+22, retail
/// exports it at boarding, pkt3003).
struct AttachmentLayout {
    static constexpr uint64_t kAlignment = 4, kInteractInfo = 6, kCharacterInfo = 8, kCombatInfo = 10,
                              kAbility = 12, kStats = 14, kInteractable = 18, kStorage = 22;
    static constexpr uint64_t kSpan = 24;
};

/// Where each actor of one launch sits in its NetGUID block.
/// Up to four child attachments fit at 128, 160, 192 and 224 (224 + 24 = 248 <= 256):
/// Corsair uses kTank1/kTank2/kRadar; Caravel uses kTank1/kTank2/kRadar/kAux4 for Auxiliary_1..4.
struct LaunchLayout {
    static constexpr uint64_t kDeployable = 0, kShip = 64, kTank1 = 128, kTank2 = 160, kRadar = 192, kAux4 = 224;
    static_assert(kShip + ShipLayout::kSpan <= kTank1);
    static_assert(kTank1 + AttachmentLayout::kSpan <= kTank2 && kTank2 + AttachmentLayout::kSpan <= kRadar &&
                  kRadar + AttachmentLayout::kSpan <= kAux4);
    static_assert(kAux4 + AttachmentLayout::kSpan <= 256);
};

}  // namespace aoc::net
