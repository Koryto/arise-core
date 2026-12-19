// ============================================================================
//  net/emitters/quest_object_emitter.h
//
//  The open of one quest object or starting-area interactable (world/
//  quest_objects.h, docs/starter-quests.md "Quest objects"): an
//  AInteractableStateMachineBase Blueprint -- FTUE_Crate, FTUE_1405_
//  CorruptedRoot, Prop_Kaelar_Male_Corpse, a Dun statue, a CSQ_INT_* prop --
//  opened the pickups' way (net/emitters/pickup_emitter.h), which is retail's
//  for the whole family: fixtures/reference trace opens the discarded
//  weapons, FTUE_1405_CorruptedRoot (pkt412, pkt454), CSQ_INT_DSP_Bottle-
//  Purple_Sparkle (pkt386) and CSQ_INT_KyronicCenser_Wall (pkt1927) with
//
//    fragment 0  the export section: the class default object with the one
//                class checksum they all carry, 2621181968, and its package,
//                PersistentLevel, and the two components under the actor --
//                actor+2 InteractableComponent 2170799233, actor+4
//                SynchronizedMontageComponent 1817361632;
//    fragment 1  SerializeNewActor (the location and all three rotation
//                axes), then the actor's block -- h1, h2, h7 FRepMovement,
//                h16 Role, h19-h22 InteractableBaseGuid, h23 the instance's
//                InteractableActorDef (0x5429e91b5880006f on the corrupted
//                root, 0x5429e6f69350000e on the censer), h26-h28 -- and the
//                InteractableComponent's.
//
//  The component: h5 the ICD (an object with none -- the bottle, the censer
//  -- sends no h5, and its class default's one input), h14 each input's PID
//  and the montage its channel plays (the corrupted root's kneel, retail's
//  leaves 9 and 10), h15 Public on all four; or, where the replay opens an
//  object of the ICD, retail's own stream before its maps. Then fields 9 and
//  10 name the viewer, input by input: visible and usable when they pass
//  the input's GameplayRequirements and the object does something here --
//  not, otherwise. Retail's own opens carry the requirements and leave the
//  maps to the client (pkt1927: both empty); these maps are what the client
//  asks first (NpcInteractableCodec: by input, then by player), and are the
//  server's answer to the same requirements.
//
//  A plain-Actor prop (`plain_actor`: Prop_SM_Chest_01a, a DefaultSceneRoot
//  and a StaticMesh under AActor) is opened the way retail opens its plain
//  Actors, which have no component of their own:
//
//    fragment 0  the class default with the plain-Actor checksum
//                (design/quest-objects.json `plain_actor_class_checksum`,
//                make_quest_objects.py PLAIN_ACTOR_CHECKSUM: the banner
//                pkt332/pkt423/pkt443, the barricade pkt122/pkt136,
//                AoCStaticMeshActor pkt341, the plot light
//                src/protocol/tools/captured_plot_light_f1031.json:22), its
//                package, PersistentLevel, and UInteractableComponent's class
//                (interactable_component_class.h), as a board's open exports it;
//    fragment 1  SerializeNewActor, then the actor's block -- h1, h2, h7
//                FRepMovement, h16 Role and the plain actor's twelve bits,
//                and no h19-h28: the banner's and the barricade's, which carry
//                no InteractableBaseGuid, actor def or component handle -- and
//                the InteractableComponent as a DYNAMIC sub-object (the
//                commission board's, commission_ic_state: h5 the ICD, h14 the
//                PID, h15 PublicInteraction, no h3), at actor + 2 as the
//                family's stably named one is.
//
//  The h7 location is written at whole centimetres, the level a class gets from AActor unless it declares another: the chest's
//  Default__ object holds no ReplicatedMovement override, as the banner's holds none (the banner's h7 is whole centimetres, pkt443).
//  The barricade's is hundredths because its base, SQ_SimpleInteractableBase_C, declares RoundTwoDecimals (pkt122).
//
//  INFERRED, not captured: the dynamic IC on a plain Actor (retail shows one on
//  characters and on the native board class only), the chest's own class
//  checksum (PLAIN_ACTOR_CHECKSUM is retail's for the four other plain Actors above), and whether
//  the client prompts for an IC its Blueprint does not hold. The IC's
//  InteractableActorDef is not sent: the plain Actor has no h23 to name it.
//  (docs/starter-quests.md 9.8)
//
//  A use (net/game_server/quest_objects.inl), retail's order for a channel
//  (the crate pick-up's, protocol/emit/cargo_actor_codec.h): the pawn's
//  ChannelingData, the IC's status with the channelling player, its ticks,
//  then the effects, 96 ClientOnDoInteract and the IC's done status; an
//  object whose actor def despawns is closed for everyone after its
//  DespawnDelayTime, and stands again after its RespawnTime.
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/net_guid_allocator.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace net {

struct QuestObjectActor {
    /// Dynamic; the IC and the montage component at ObjectId + 2 and + 4.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path;                 // "/Game/<package>.<Class>_C"
    uint32_t class_checksum = 2621181968u;
    double x_cm = 0, y_cm = 0, z_cm = 0, pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
    std::array<uint32_t, 4> base_guid{};    // InteractableBaseGuid: stable, non-zero
    uint64_t actor_def = 0;                 // h23; 0 sends none
    /// The component's rep layout: `ic` written (its maps unset), or
    /// retail's own stream when `ic_rep_layout_bits` is set.
    protocol::emit::InteractableState ic;
    std::vector<uint8_t> ic_rep_layout;
    size_t ic_rep_layout_bits = 0;
    /// A plain AActor Blueprint with a runtime IC (see the header's last
    /// section): `class_checksum` is the plain-Actor one, the IC is the
    /// commission board's with `ic.component_def` and `ic.inputs[0]`, and the
    /// actor sends no base guid, actor def or component handles. It refuses
    /// anything the board's IC cannot carry: a second input, an icon, a fail
    /// message, a retail layout.
    bool plain_actor = false;
};

/// The viewer's items in the component's two FastMaps, one per input.
struct QuestObjectMaps {
    struct Entry {
        int32_t zone = 0;
        bool visible = true, usable = true;
    };
    std::optional<std::array<uint32_t, 4>> viewer;
    std::vector<Entry> entries;
    uint32_t array_key = 2;                 // GuidBoolMapCodec::kLiveArrayKey
};

class QuestObjectEmitter {
public:
    static constexpr uint32_t kClassChecksum = 2621181968u;
    static constexpr uint32_t kInteractableChecksum = 2170799233u;
    static constexpr uint32_t kMontageChecksum = 1817361632u;
    static constexpr uint64_t kInteractableOffset = 2, kMontageOffset = 4;

    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    static protocol::emit::FIntrepidNetworkGUID montage(const protocol::emit::FIntrepidNetworkGUID& actor);

    /// The class default's export, with its package as its outer: `cdo_id` and
    /// `package_id` are the open's own (build_payload hashes them from the
    /// names; the plot light's fixture names retail's).
    static protocol::emit::ExportEntry class_export(const std::string& cdo_name, uint64_t cdo_id, uint32_t checksum,
                                                    const std::string& package, uint64_t package_id);
    /// The actor's rep-layout stream.
    static protocol::emit::BunchWriter actor_state(const QuestObjectActor& object);
    /// The IC's stream: its rep layout, then the viewer's two maps.
    static protocol::emit::BunchWriter interactable_state(const QuestObjectActor& object, const QuestObjectMaps& maps);
    /// The map items for the viewer, as the open and a delta carry them:
    /// input n's is ReplicationID n + 1, keyed by its zone.
    static protocol::emit::StateMapItem map_item(const QuestObjectMaps& maps, size_t n, bool gameplay);
    /// The open's payload, the export section first; `split` is where the
    /// exports end.
    static protocol::emit::BunchWriter build_payload(const QuestObjectActor& object, const QuestObjectMaps& maps,
                                                     size_t& split);
    /// The open in its fragments, headers included, ready to send.
    static std::vector<protocol::emit::BunchWriter> build_open(const QuestObjectActor& object, uint32_t channel,
                                                               uint32_t ch_sequence, const QuestObjectMaps& maps);
    /// A later block on the IC: `body` with its rep layout (a status, the
    /// channellers), or -- `rep_layout` false -- the map deltas alone.
    static protocol::emit::BunchWriter ic_block(const QuestObjectActor& object,
                                                const protocol::emit::BunchWriter& body, bool rep_layout = true);
};

}}  // namespace aoc::net
