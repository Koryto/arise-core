// ============================================================================
//  net/emitters/mailbox_emitter.h
//
//  The open of one town mailbox, the Blueprint actor Mailbox_C (docs/mail.md
//  "The mailbox"): held bit for bit to retail's two captured opens, Wildport
//  at level 3 (captures.zip unstuck_death_dying, frame 3067) and Kal Torhum at
//  level 4 (pcap_zip_all.zip "aoc character Unstuck to Home", frame 3536;
//  src/protocol/tools/captured_mailbox_open_*). SEEN in both:
//
//    fragment 0  the export section: Default__Mailbox_C (class checksum
//                3382407127) under its package
//                /Game/DesignAssets/Node/ServiceBuildings/Default/Warehouse/
//                KAE/Mailbox, PersistentLevel <- Verra_World_Master, and ONE
//                component under the actor, at actor + 2, whose path is
//                spelled "Interactable" (checksum 2170799233). No NodePlot,
//                montage or map-registration component.
//    fragment 1  SerializeNewActor, then two blocks:
//                  the actor:  the crafting station's plain-actor layout
//                              exactly (347 bits: h1 0, h2 1, h7 the
//                              movement in whole cm and a yaw byte, h16 Role
//                              2, the twelve bits 0x840, h19-h22 an FGuid,
//                              end) -- that FGuid is the mailbox's own, the
//                              MailboxGuid the 199 names (Kal Torhum's
//                              b107c2d4-221b4dc3-b8e876f2-57212859 is the
//                              199's in the entitlements capture, one
//                              session);
//                  the IC:     h14 [u16 4] and input 0's PID OpenMailbox
//                              0x5429e6630ae10001 alone (no mounted mode, no
//                              icon), h15 CurrentState 1 (PublicInteraction)
//                              on inputs 0-3, end, then the two FastMaps.
//
//  What retail sends that this does not: h3, the other players' use of the IC
//  (not sent by us, as a station sends none). No h5 (ICD) is sent by retail
//  either: the town mailbox's interaction is its Blueprint IC's own.
//
//  CraftingStationEmitter cannot be used as it is: it writes the mounted-mode
//  leaf and two more components, and names its IC export
//  InteractableComponent, and a client that cannot bind the stably named
//  subobject by its path shows no prompt.
// ============================================================================
#pragma once

#include "net/emitters/crafting_station_emitter.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace net {

struct MailboxPlacement {
    /// Dynamic (even, non-zero); the IC is the GUID at ObjectId + 2.
    protocol::emit::FIntrepidNetworkGUID actor;
    std::string class_path = "/Game/DesignAssets/Node/ServiceBuildings/Default/Warehouse/KAE/Mailbox.Mailbox_C";
    /// The class default object's and its package's NetGUIDs; zero derives them from the paths (NpcEmitter::asset_object_id).
    /// The test sets retail's (7024782054968267495, 383209683760337351) to compare bits.
    uint64_t class_default_id = 0, class_package_id = 0;
    uint32_t class_checksum = 3382407127u;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    /// h19-h22: the mailbox's FGuid, the MailboxGuid of its 199 (MailboxEmitter::mailbox_guid_for).
    std::array<uint32_t, 4> mailbox_guid{};
    /// h14[0]'s PlayerInteractDefinition: OpenMailbox, whose response is OpenMailWindow (EActionResponse 24).
    uint64_t input = 0x5429e6630ae10001ULL;
};

class MailboxEmitter {
public:
    static constexpr uint32_t kClassChecksum = 3382407127u;
    static constexpr uint32_t kInteractableChecksum = 2170799233u;
    static constexpr uint64_t kInteractableOffset = 2;
    static constexpr uint64_t kOpenMailboxPid = 0x5429e6630ae10001ULL;
    static constexpr const char* kInteractablePath = "Interactable";

    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor);
    /// The MailboxGuid of the spawn `key` (PlotActorSpawn::key): stable across restarts, never zero, shaped as retail's (a
    /// version nibble 4, variant bits 10). Whether retail's is stable across restarts is UNKNOWN; the client only echoes it.
    static std::array<uint32_t, 4> mailbox_guid_for(const std::string& key);

    /// Why `mailbox` is refused, or an empty string: every condition build_open throws std::invalid_argument for.
    static std::string refusal(const MailboxPlacement& mailbox);

    /// The actor's rep-layout stream, 347 bits.
    static protocol::emit::BunchWriter actor_state(const MailboxPlacement& mailbox);
    /// The IC's stream: no h3, h14 (the PID alone), h15 (PublicInteraction x4), the end, the maps.
    static protocol::emit::BunchWriter interactable_state(const MailboxPlacement& mailbox, const CraftingStationMaps& maps);
    /// `split` receives the export section's end bit; with `with_exports` false (a dormant view's reopen) there is no section
    /// and it is 0.
    static protocol::emit::BunchWriter build_payload(const MailboxPlacement& mailbox, const CraftingStationMaps& maps,
                                                     size_t& split, bool with_exports = true);
    static std::vector<protocol::emit::BunchWriter> build_open(const MailboxPlacement& mailbox, uint32_t channel,
                                                               uint32_t ch_sequence, const CraftingStationMaps& maps,
                                                               bool with_exports = true);
};

}}  // namespace aoc::net
