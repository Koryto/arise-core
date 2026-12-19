#pragma once
// ============================================================================
//  features/freeholds/wire/freehold_open_codec.h
//
//  What the server sends so that a client draws a freehold's buildings, its well, its storage chest and its bed: the open of one of
//  the three Blueprints, the open of the well, the open of the chest and the open of the bed. Nothing here is captured: no capture
//  holds a freehold Blueprint, and the well is placed in no level (docs/freeholds.md, "Retail's purchase"). The shapes are built
//  from the game archive (not in the repo; paths below are under its extracted/json/AOC/Content/DesignAssets/) and from the SDK, and
//  the building probe of 2026-10-10 is what showed that a real client takes them (docs/freeholds.md, "Building probe 2026-10-10").
//  Where a part stands is not decided here: the opens take a FreeholdTransform, and FreeholdLayout::part_at
//  (features/freeholds/data/freehold_layout.h) is what turns a Blueprint's origin and yaw into the place of the Blueprint's parts,
//  the well, the chest and the bed among them.
//
//  * The buildings are the Blueprints BP_MvP_Freehold_01, _02 and _03, whose native parent is FreeholdActor
//    (System/PlayerHousing/BP_MvP_Freehold_01.json:70-72, the same lines of _02 and _03). FreeholdActor's only property is
//    InteractVolume and it is not Net (client type layout), so the open of one is a
//    bare class open -- the export chain and SerializeNewActor, NpcEmitter::build_class_payload -- with no property block at all.
//    The probe sent them so, and they drew: the house stood on the ground where the open's z was the server's ground, and the
//    fence posts showed at normal height. A fourth Blueprint, which draws the fence and no house, was sent so as well; the server
//    does not open it and the codec has no row for it (docs/freeholds.md, "Building probe 2026-10-10" and "What stands").
//  * The well is a child actor of those Blueprints and an InteractableStateMachineBase, the family the quest objects belong to
//    (Interactables/Freehold/Freeholds_Interactable_Well.json:77-79 names its InteractableActorDef). The client's
//    UChildActorComponent::CreateChildActor is read to spawn no child of a replicated class when the owner's Role is not the
//    Authority (exe protocol-ref: a protocol analysis with no dump in docs/protocol notes, read in the RE pass of 2026-10-10), and the probe's
//    Blueprints came without their well, and the chest was not reported, which is what that reading predicts. So the well gets
//    an open of its own, the quest objects' (net/emitters/quest_object_emitter.h), at the place FreeholdLayout gives it. Opened
//    so it appeared, could be targeted, and F on it sent the pawn's field 78, naming the well's InteractableComponent: the
//    actor's id plus 2.
//  * The storage chest is the Blueprints' other child actor of that family: a Blueprint of the native InteractableStateMachineBase,
//    the well's parent (Housing/Freehold_Interactable_Storage_Chest_01.json:34-37), made a child of each of the three
//    (System/PlayerHousing/BP_MvP_Freehold_01.json:468-498, and likewise _02 and _03), so the client spawns it no more than it
//    spawns the well. It gets an open of its own, the well's: the quest objects' (net/emitters/quest_object_emitter.h), at the place
//    FreeholdLayout gives it, with its own class, its own InteractableActorDefId (the Blueprint's :73-75) and its own index for the
//    InteractableBaseGuid, and the well's one input -- the class default IC's pid -- and the family's class checksum. That the
//    chest's input is the well's is INFERRED: the class default IC has no property of its own to tell them apart. The probe of
//    2026-10-14 opened the chest so, and F on it reached the server as the pawn's field 78 naming its InteractableComponent, the
//    actor's id plus 2, as at the well (docs/freeholds.md, "Probe 2026-10-14: the chest, the bed and the rootball").
//  * The bed is the house's child, not the Blueprint's: the client builds the house, the house builds a bed of its own, and that bed
//    never had a guid and never registered with the interaction subsystem (the client's DeregisterWithSubsystem warning), so F on it
//    did nothing. The bed the server opens is another actor, meant to stand on top of the house's at the place
//    FreeholdLayout::bed_offset gives (the house's place with the bed's own in the house). It is the third of the family, a Blueprint
//    of the native InteractableStateMachineBase (Housing/Freeholds_Interactable_Bed_01.json:34-37), with its own class, its own
//    InteractableActorDefId (:73-75), its own index for the InteractableBaseGuid and, unlike the chest, its own input: the Blueprint's
//    class default IC names the PlayerInteractionDef Furniture_Bed_Freehold (:124-126), so the input is read, not inferred. The class
//    checksum is the family's. The probe of 2026-10-14 opened the bed so and F on it reached the server as the pawn's field 78
//    naming its InteractableComponent, the actor's id plus 2, with no checksum mismatch in the client's log (docs/freeholds.md,
//    "Probe 2026-10-14: the chest, the bed and the rootball"). Whether the opened bed and the house's own show as one bed or as two
//    was not recorded.
//  * No dialogue message is here. The probe's 258 ClientSetDialogue, as it was built, opened no window (docs/freeholds.md,
//    "Building probe 2026-10-10").
// ============================================================================
#include "features/freeholds/data/freehold_layout.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

enum class FreeholdBuilding { Freehold01, Freehold02, Freehold03 };

class FreeholdOpenCodec {
public:
    // The class paths, "/Game/<package>.<Class>_C" as NpcEmitter::build_class_payload and the quest objects take them.
    // The packages are the archive files System/PlayerHousing/BP_MvP_Freehold_0N.json and
    // Interactables/Freehold/Freeholds_Interactable_Well.json (docs/freeholds.md, "Retail's purchase", names the classes).
    static constexpr std::string_view kFreehold01Class =
        "/Game/DesignAssets/System/PlayerHousing/BP_MvP_Freehold_01.BP_MvP_Freehold_01_C";
    static constexpr std::string_view kFreehold02Class =
        "/Game/DesignAssets/System/PlayerHousing/BP_MvP_Freehold_02.BP_MvP_Freehold_02_C";
    static constexpr std::string_view kFreehold03Class =
        "/Game/DesignAssets/System/PlayerHousing/BP_MvP_Freehold_03.BP_MvP_Freehold_03_C";
    static constexpr std::string_view kWellClass =
        "/Game/DesignAssets/Interactables/Freehold/Freeholds_Interactable_Well.Freeholds_Interactable_Well_C";
    // The well's InteractableActorDefId, Interactables/Freehold/Freeholds_Interactable_Well.json:77-79: the record
    // Freehold_Well_PurchaseDialog_Interactable of the client's design data (where it is in the archive: docs/freeholds.md:242-245,
    // "What stands").
    static constexpr uint64_t kWellActorDef = 6064632751423488000ULL;
    // The chest's class: the package Housing/Freehold_Interactable_Storage_Chest_01.json:27 and the class there, :24.
    static constexpr std::string_view kChestClass =
        "/Game/DesignAssets/Housing/Freehold_Interactable_Storage_Chest_01.Freehold_Interactable_Storage_Chest_01_C";
    // The chest's InteractableActorDefId, Housing/Freehold_Interactable_Storage_Chest_01.json:73-75 (6064632976782458880): the record
    // Freehold_StorageChest_Interactable of extracted/design-data/InteractableActorDef.json in the game archive (its key ends in
    // that id; its `Guid` is on line 10289 and its `Name` on 10291).
    static constexpr uint64_t kChestActorDef = 0x5429e78f823d0000ULL;
    // The bed's class: the package Housing/Freeholds_Interactable_Bed_01.json:27 and the class there, :24.
    static constexpr std::string_view kBedClass =
        "/Game/DesignAssets/Housing/Freeholds_Interactable_Bed_01.Freeholds_Interactable_Bed_01_C";
    // The bed's InteractableActorDefId, Housing/Freeholds_Interactable_Bed_01.json:73-75 (6064632950024437760): the record
    // Freeholds_Interactable_Bed_InteractionDef of extracted/design-data/InteractableActorDef.json in the game archive (its key ends
    // in that id; its `Guid` is on line 10247 and its `Name` on 10249).
    static constexpr uint64_t kBedActorDef = 0x5429e78947560000ULL;
    // The bed's one input: the PlayerInteractionDef its class default IC names, Housing/Freeholds_Interactable_Bed_01.json:124-126
    // (6064633107863109632): the record Furniture_Bed_Freehold of extracted/design-data/PlayerInteractionDef.json in the game archive
    // (its `Guid` is on line 159777 and its `Name` on 159779). The record is for the estate's owner alone: its ActivePredicate is
    // Freehold_ClientIsEstateOwner (:159685-159687), which the probe saw the client evaluate and not enforce.
    static constexpr uint64_t kBedPid = 0x5429e7ae07410000ULL;

    /// The class path of one of the three Blueprints.
    static std::string_view class_path(FreeholdBuilding building);

    /// The bare class open of one Blueprint in its fragments, headers included, ready to send: the same shape as
    /// SkeletalMeshActorEmitter::build_open without the mesh. `at` is the Blueprint's origin and yaw. The actor has no property
    /// block at all, which is how the probe's four Blueprints drew. Throws std::invalid_argument for a channel outside 1..32767
    /// or no actor.
    static std::vector<BunchWriter> building_open(FreeholdBuilding building, const FIntrepidNetworkGUID& actor,
                                                  const aoc::freeholds::FreeholdTransform& at, uint32_t channel,
                                                  uint32_t ch_sequence);

    /// The well's open, the quest objects' way (QuestObjectEmitter::build_open): the one input `pid` (the class default
    /// IC's, QuestObjectCatalog::default_pid), the family's `class_checksum` (QuestObjectCatalog::class_checksum), and
    /// `viewer` -- the character's guid words -- visible and usable on input 0. `at` is where the well itself stands, not the
    /// Blueprint's origin.
    static std::vector<BunchWriter> well_open(const FIntrepidNetworkGUID& actor, const aoc::freeholds::FreeholdTransform& at,
                                              uint64_t pid, const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                              uint32_t channel, uint32_t ch_sequence);

    /// The storage chest's open, the well's way: the same quest objects' open (QuestObjectEmitter::build_open) of an object with
    /// the chest's own class, actor def and InteractableBaseGuid index, the one input `pid`, the family's `class_checksum`, and
    /// `viewer` visible and usable on input 0. That the input is the well's (the class default IC's pid) is INFERRED, see above.
    /// `at` is where the chest itself stands (FreeholdLayout::chest_offset through part_at), not the Blueprint's origin. Throws
    /// std::invalid_argument for a channel outside 1..32767.
    static std::vector<BunchWriter> chest_open(const FIntrepidNetworkGUID& actor, const aoc::freeholds::FreeholdTransform& at,
                                               uint64_t pid, const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                               uint32_t channel, uint32_t ch_sequence);

    /// The bed's open, the well's and the chest's way (QuestObjectEmitter::build_open) of an object with the bed's own class, actor
    /// def and InteractableBaseGuid index, its one input kBedPid, the family's `class_checksum`, and `viewer` visible and usable on
    /// input 0. The caller passes no pid: the bed's is the Blueprint's own. `at` is where the bed itself stands
    /// (FreeholdLayout::bed_offset through part_at), not the Blueprint's origin. Throws std::invalid_argument for a channel outside
    /// 1..32767.
    static std::vector<BunchWriter> bed_open(const FIntrepidNetworkGUID& actor, const aoc::freeholds::FreeholdTransform& at,
                                             const std::array<uint32_t, 4>& viewer, uint32_t class_checksum, uint32_t channel,
                                             uint32_t ch_sequence);
};

}  // namespace aoc::protocol::emit
