#pragma once
// Who rides what (docs/mounts.md).
//
// `UCharacterSecondaryInfo` is the component every character exports as
// **InteractInfo**. Two of its replicated properties make a mount a mount:
//
//   handle 3  MountPtr   the character's mount
//   handle 7  RiderPtr   the mount's rider
//
// Both are weak object references, which travel as the 128-bit
// FIntrepidNetworkGUID of the actor -- the same encoding that made an
// ability's instigator resolve. The handles come from the client's own
// registration records (`design generator handles MountPtr`).
// The mount's RiderPtr is written by NpcEmitter::rider_block.
//
// Two mount lifecycles were built side by side, and both wrote their blocks
// here. The one net/game_server/ runs is decoded against retail's
// movement_mounts opens (`rider_interaction`, `seated_on(..., mesh, socket)`,
// `attachment_state`, `detachment`, `detached`). Three builders of the other
// write what those already write -- `interaction_block`, `unseated` and the
// `seated_on(..., socket, mesh, zone, scale)` overload -- and each says which
// of them it duplicates. They stay only while something in net/game_server/
// still calls them; once nothing does, they and the cases in
// test_mount_codecs.cpp that go with them can be deleted. `moving` and
// `standing_still` write what NpcEmitter::movement_update writes for a
// creature (see `moving`). The rest of the other lifecycle's builders (the
// mount's summon and dissolve flags, its re-summon cooldown, MountablePet,
// the controller's own attachment, the mount's identity and combat info, the
// ride input's own state) have no counterpart and are written only here.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <cstdint>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

class MountLinkCodec {
public:
    struct Reference {
        uint64_t object_id = 0;
        uint32_t server_id = 0;
        uint32_t randomizer = 0;
    };

    // An FGuid as the client's own records carry it, four words A..D: a
    // character's CharacterGuid, an item instance's.
    using Guid = std::array<uint32_t, 4>;

    static constexpr uint64_t kMountPtr = 3;

    // The character now rides `mount`; a zero GUID clears the link again.
    static BunchWriter mounted(uint64_t interact_info_guid, uint64_t mount_object_id, uint32_t server_id,
                               uint32_t randomizer);

    // The same, addressed to the InteractInfo component by its whole NetGUID (`interact_info`) and naming the mount by one
    // (`mount`; a zero object id clears the link): the form for a pawn whose components were exported by an open of ours
    // (another player's body, PlayerBody::at). `mounted` names the component by its object id alone.
    static BunchWriter mounted_at(const Reference& interact_info, const Reference& mount) {
        BunchWriter properties;
        properties.write_bit(0);      // no checksum, the property stream's first bit
        properties.write_sip(kMountPtr);
        properties.write_uint64(mount.object_id);
        properties.write_uint32(mount.server_id);
        properties.write_uint32(mount.randomizer);
        properties.write_sip(0);      // end of the changed handles
        return subobject(interact_info, properties);
    }

    // The mount a player has summoned, ridden or not: retail sets it at the
    // summon (mount_summon_raptor 3.347) and clears it when the mount has
    // dissolved. It is what fills the Skillbook's Vehicle & Mount section.
    static constexpr uint64_t kMountablePet = 6;

    // The character has `mount` out; a zero GUID says it is gone.
    static BunchWriter summoned(uint64_t interact_info_guid, uint64_t mount_object_id, uint32_t server_id,
                                uint32_t randomizer) {
        return component(interact_info_guid, kMountablePet, mount_object_id, server_id, randomizer);
    }

    // The character's combat pets: `PetArray` (handle 10, TArray of
    // FCombatPetInfo {PetPtr weak ref, SpawnEffectId int64},
    // client type layout) and `PetSpawnerEffectId`
    // (handle 11), both on the owner's InteractInfo
    // (client type layout; handles from
    // docs/game/re/other-player-layout.json). OnRep_Pets feeds the HUD's
    // HandlePetsChanged (classes.hpp:7309); the pet's own CreatureOwnerGuid
    // says whose it is, this is the owner's side of the link.
    // A dynamic array as FRepLayout writes one: handle, raw u16 count, per
    // element its leaf handles (index * 2 + leaf), 0 ends the array.
    // `pet` with a zero object id empties the array and zeroes the id.
    static constexpr uint64_t kPetArray = 10;
    static constexpr uint64_t kPetSpawnerEffectId = 11;
    static BunchWriter combat_pets(uint64_t interact_info_guid, const Reference& pet, uint64_t spawn_effect_id) {
        if (!interact_info_guid) throw std::invalid_argument("InteractInfo GUID must be set");
        return write_subobject_rep_layout_block({interact_info_guid, 0, 0}, combat_pets(pet, spawn_effect_id));
    }
    // The property stream alone.
    static BunchWriter combat_pets(const Reference& pet, uint64_t spawn_effect_id) {
        const bool has = pet.object_id != 0;
        BunchWriter properties;
        properties.write_bit(0);      // no checksum
        properties.write_sip(kPetArray);
        properties.write_uint16(has ? 1 : 0);
        if (has) {
            properties.write_sip(1);  // [0].PetPtr
            write_reference(properties, pet);
            properties.write_sip(2);  // [0].SpawnEffectId
            properties.write_uint64(spawn_effect_id);
        }
        properties.write_sip(0);      // end of PetArray's own stream
        properties.write_sip(kPetSpawnerEffectId);
        properties.write_uint64(has ? spawn_effect_id : 0);
        properties.write_sip(0);      // end of the changed handles
        return properties;
    }

    // The pet's current order and stance on the owner's side:
    // `PetCommandAbilityId` (handle 8, int64, RepNotify OnRep_PetCommandAbility)
    // and `PetStance` (handle 9, EPetCommandStance as a byte: Aggressive 1,
    // Defensive 2, Passive 3), client type layout,
    // handles from docs/game/re/other-player-layout.json. With PetArray set
    // and these zero the pet bar showed but no press reached the server
    // (Summoner pass round 10); UseActionbarSlot's CanEverUseActionbarSlot
    // gate refuses silently (docs/abilities.md), and these are the only
    // replicated pet-command fields on a character. A hypothesis until a
    // round shows presses arriving.
    static constexpr uint64_t kPetCommandAbilityId = 8;
    static constexpr uint64_t kPetStance = 9;
    // An enum travels in CeilLogTwo(_MAX + 1) bits (owner_info_codec.h);
    // EPetCommandStance_MAX is 4 (client type layout), so 3.
    // At 8 the client read five bits of the end marker as the stance and then
    // failed on the rest ("ReadFieldHeaderAndPayload: Error reading numbits
    // ... InteractInfo, OutField: bReplicates", 8 per Summoner round 11).
    static constexpr int kPetStanceBits = 3;
    static BunchWriter pet_command(uint64_t interact_info_guid, uint64_t command_ability, uint8_t stance) {
        if (!interact_info_guid) throw std::invalid_argument("InteractInfo GUID must be set");
        return write_subobject_rep_layout_block({interact_info_guid, 0, 0}, pet_command(command_ability, stance));
    }
    // The property stream alone.
    static BunchWriter pet_command(uint64_t command_ability, uint8_t stance) {
        BunchWriter properties;
        properties.write_bit(0);      // no checksum
        properties.write_sip(kPetCommandAbilityId);
        properties.write_uint64(command_ability);
        properties.write_sip(kPetStance);
        properties.write_bits(stance, kPetStanceBits);
        properties.write_sip(0);      // end of the changed handles
        return properties;
    }

    // Whose creature this is: `CreatureOwnerGuid`, an FGuid on the same
    // component, handles 22..25 -- one command per word, the way
    // BaseCharacterInfo's CharacterGuid is 3..6. Derived from the
    // registration records (22, after bInteractObject's 21, which was read
    // off the live RepLayout), and it is the one thing retail's InteractInfo
    // carries in every one of its six mount opens (pcaps/captures.zip,
    // captures/movement_mounts): the four words are Otso's on all five of
    // his mounts and another player's on the sixth.
    //
    // What it is for: `ABaseCharacter::GetCreatureOwner` (protocol-ref)
    // takes InteractInfo+0x1D8, this field, and looks it up in the world's
    // character registry -- a TMap from FGuid to character at
    // subsystem+0x50 (the find is protocol-ref) that every character enters
    // under its own BaseCharacterInfo.CharacterGuid at +0x118 (protocol-ref,
    // called with exactly that from protocol-ref, and from protocol-ref after
    // an old key is taken out). So the owner's GUID is the
    // player's CharacterGuid, and without it GetCreatureOwner -- and
    // Mount_Base's GetMountOwner, which only calls it -- is null. A property
    // stream, for a block of the mount's open.
    static constexpr uint64_t kCreatureOwnerGuid = 22;

    static BunchWriter creature_owner(const std::array<uint32_t, 4>& owner);
    // The same property stream as a block of its own, addressed to the
    // creature's InteractInfo -- CreatureOwnerGuid A..D, handles 22-25, as
    // retail's summon open carries them. For an open whose component blocks
    // are appended one by one (a summoned pet's `ClassSpawnOptions::blocks`),
    // where NpcEmitter::build_mount_payload writes the stream above into the
    // mount's InteractInfo block itself.
    static BunchWriter creature_owner(const Reference& interact_info, const Guid& owner) {
        return subobject(interact_info, creature_owner(owner));
    }

    // `UMountComponent::ItemInstanceGuid`, handles 5..8 of the mount
    // component: the item instance the mount was summoned from. Retail
    // writes it in every mount open of the same capture, and the same four
    // words on the two summons of one item (pkts 1025 and 3761). Also a
    // property stream for the open.
    static constexpr uint64_t kItemInstanceGuid = 5;
    // `UMountComponent::OriginalMountClass` (TSubclassOf, handle 4): the class of the real mount under a cosmetic.
    // docs/mounts.md:503-509 (handle table of client_routine, protocol notes); the Hammer Ram
    // opened as the Timeless Terrapin has it on its GroundMountComponent as [SIP 4][u64 ObjectId][u32 0][u32 0] right
    // before SIP 5..8 (aoc_tank_mounts_20260212_142505.pcap pkt 73 ch 15, tools/decode_mount_opens.py).
    static constexpr uint64_t kOriginalMountClass = 4;

    static BunchWriter summoned_from(const std::array<uint32_t, 4>& item_instance);

    // Seating: the rider's own actor block. `AttachmentReplication` is not
    // one command but its six members, and the live RepLayout of
    // PlayerPawn_C numbers them 9 AttachParent, 10 LocationOffset,
    // 11 RelativeScale3D, 12 RotationOffset, 13 AttachSocket,
    // 14 AttachComponent (protocol notes names the same
    // property, design generator gives the handles).
    //
    // 14 names the mount's `CharacterMesh0`. None of retail's twelve blocks
    // ever carries 10, 11, 12 or 13: each one sends only 9 (AttachParent)
    // and, right after it, 14. Pkt 1105 body bit 313 is exactly bit 177
    // (handle 9's own SIP+128-bit reference) plus 136, so 14 follows 9 with
    // nothing between them. Retail sends 14 in every get-on (pkts 458, 1105,
    // 1832, 2321, 3090, 3859) and nulls it in every get-off (pkts 303, 598,
    // 1437, 1981, 2617, 3400). Without it the client's attach handler
    // (protocol-ref, protocol notes) falls back to
    // `AttachParent`'s own root component -- the mount's capsule, which is
    // the low seat this closes. (The same in mount_mounting_raptor 3.584, and
    // for a Ram in another session with socket MountSocket: the socket
    // resolves on the skeleton rather than on the capsule.)
    static constexpr uint64_t kAttachParent = 9, kAttachSocket = 13, kAttachComponent = 14;

    static constexpr uint64_t kLocationOffset = 10, kRelativeScale = 11, kRotationOffset = 12;

    // Hanging the rider off the mount is not the same as seating it. AoC
    // keeps its own `FAttachmentState` on `ABaseCharacter`, replicated member
    // by member (handles 52..63 of PlayerPawn_C, live RepLayout), and
    // `OnRep_AttachmentState` is what puts the character *into* the seat:
    // riding animation, camera, and the collision the passenger has to give
    // up. `bAttachParentValid` is the flag that whole path hangs on.
    //
    // Measured with the player on a Gryphon and the engine attachment already
    // in place: `bAttachParentValid` was 0, so the client kept the rider's
    // capsule at full Pawn collision sitting on the mount's own capsule. The
    // mount's movement component then took the input -- acceleration 2048,
    // MovementMode Flying -- and every sweep was blocked by its own
    // passenger, which is why velocity stayed exactly zero while camera and
    // jump worked (docs/mounts.md).
    static constexpr uint64_t kAttachParentValid = 63;

    // The whole `FAttachmentState`, which travels as handles 52..63: the
    // twelve members of the SDK's struct (docs/client type layout, GameSystemsPlugin_
    // structs.hpp:16609; `ABaseCharacter::AttachmentState`, classes.hpp:3984,
    // Net and RepNotify), one handle each in the order declared there. This
    // sends all twelve every time; retail sends the ones that change
    // (`attachment_state`). (This used to say that sending only
    // `bAttachParentValid` never runs `OnRep_AttachmentState`, because the
    // flag it sets first, character+0xCC9, read 0 afterwards. That reading
    // proves nothing: the consumer at protocol-ref applies the state once
    // +0xCC8 and +0xCC9 are both set and then clears the two with one word
    // write at protocol-ref, so 0 is what a notify that ran leaves behind --
    // docs/mounts.md.)
    // The zone retail's rider takes getting on, on all six summons of
    // movement_mounts (pkts 458, 1105, 1832, 2321, 3090, 3859).
    static constexpr uint16_t kRiderZone = 2;
    static constexpr uint64_t kInteractableZoneID = 52, kGrabCamera = 53, kUseCameraLag = 54,
                              kCameraLag = 55, kAttachmentControlRotation = 56,
                              kLockRollPitchOnDetach = 57, kFaceTowardDetachTarget = 58,
                              kCameraSocketName = 59, kCameraBlendTime = 60,
                              kInterruptMontages = 61, kClientLerpToAttachment = 62;

    // `AActor::Owner`, handle 15. A possessed pawn is owned by its controller;
    // measured live, both the rider and the spawned mount had a null owner,
    // and `OnRep_AttachmentState` reads the rider's owner directly.
    //
    // It is also what carries the pawn's server RPCs while it is ridden. The
    // client sends a server RPC only through the actor's owning connection:
    // `APawn::GetNetConnection` is its Controller's, else AActor's, which is
    // its Owner's. The seat clears the rider's Controller (as retail's does),
    // so with no Owner either the client drops every pawn RPC of the ride
    // -- AOC.log: "No owning connection for actor PlayerPawn_C_...
    // Function ServerSetActiveTarget will not be processed", 2026-10-10 --
    // and a creature targeted from the saddle never reaches the server.
    // Retail's rider keeps one: none of its twelve seat and unseat blocks
    // writes 15 (movement_mounts, rider channel 9), yet its client sends
    // ServerSetActiveTarget mid-ride (C>S rpc pkt 3214, naming its own
    // mount, 1894578: proof of the connection, not of a creature targeted
    // from the saddle). `possessed_pawn` below gives ours its Owner at login.
    static constexpr uint64_t kOwner = 15;

    static BunchWriter owned_by(uint64_t controller_object_id, uint32_t server_id, uint32_t randomizer);
    static BunchWriter owned_by(const Reference& controller) {
        return owned_by(controller.object_id, controller.server_id, controller.randomizer);
    }

    // What the controller itself has to know. Possessing the mount is only
    // half of riding: the client drives an actor through
    // `ControlledExternalPawn`, and the character it left behind through
    // `ControllersOriginalPawn`. Both are replicated properties of
    // `AAoCPlayerController`, so they are the server's to set; with the
    // second one null the client possesses the mount, turns its camera and
    // jumps, but never feeds its movement axes into anything
    // (docs/mounts.md).
    //
    //   handle 49  ControllersOriginalPawn  the player's own character
    //   handle 50  ControlledExternalPawn   the actor being driven
    //
    // Read out of the running client's own AoCPlayerControllerBP_C
    // RepLayout (design generator), not counted.
    //
    // Retail's own capture of a player getting on sets neither. Its
    // controller is attached to the mount and its `Pawn` names the mount,
    // and that is all (mount_mounting_raptor 3.583, decoded in the
    // 2026-09-23 structure audit) -- see `controller_drives` below. A mount
    // lifecycle that drives the mount through these two is doing what an
    // earlier build of ours did, not what the game does.
    static constexpr uint64_t kControllersOriginalPawn = 49, kControlledExternalPawn = 50;

    // A zero `external` hands control back to the original pawn, which is
    // what dismounting asks for.
    static BunchWriter controls_external(const Reference& original, const Reference& external);

    // Possessing the mount has to release the character. `APawn::Controller`
    // is replicated (handle 22 of PlayerPawn_C, live RepLayout), and UE's own
    // Possess clears it on the pawn it leaves behind. Measured while mounted,
    // this server left *both* pawns pointing at the same controller -- a state
    // retail never has, and one the client's "does this character belong to
    // the local player" checks read (`APawn::IsLocallyControlled`, vtable
    // slot 0x8d8, is Controller plus Controller->IsLocalController).
    static constexpr uint64_t kController = 22;

    static BunchWriter controlled_by(uint64_t controller_object_id, uint32_t server_id, uint32_t randomizer);
    // A null controller: the character is no longer the one being driven.
    static BunchWriter unpossessed() { return controlled_by(0, 0, 0); }

    // The rest of what retail writes on an actor that changes hands at a
    // mount-up or dismount, besides Owner 15 and Controller 22 above:
    // RemoteRole 8 (three raw bits: SimulatedProxy 1, AutonomousProxy 2),
    // RemoteViewPitch 19 (a uint16) and PlayerState 21
    // (mount_mounting_raptor 3.584, mount_unmounting_raptor 4.644).
    //
    // ReplicatedMovementMode, 33, is recorded and never sent. Retail writes
    // it as 0 on the seated rider, and that byte is packed -- the movement
    // mode in the high nibble, GroundMovementMode in the low one -- so 0
    // leaves the character with no ground mode to land in. Sent, it had the
    // player falling for ever after they got off, since nothing here puts
    // the mode back and `unseated` does not carry it either (live,
    // 2026-09-23). Retail sends it and its riders walk away fine; until we
    // know what else retail does that we do not, this stays out rather than
    // being sent and half-undone.
    static constexpr uint64_t kRemoteRole = 8, kPlayerState = 21, kReplicatedMovementMode = 33,
                              kRemoteViewPitch16 = 19;

    // AoC's own `FAttachmentState`, as its own block: a separate block is
    // what a server sending two distinct properties produces, so that is
    // what this sends (docs/mounts.md). Whether `OnRep_AttachmentState` runs
    // is not settled by the byte it writes first, character+0xCC9, reading
    // 0 -- the consumer at protocol-ref clears it after applying the state --
    // and the measurement that it was followed by (the rider's capsule to
    // QueryOnly, MOVE_None) fits the notify having run. `attached` is
    // `bAttachParentValid`; the dismount sends the same struct with it clear.
    //
    // Where the values come from. Retail's own rider is in movement_mounts
    // (pcaps/captures.zip; `tools/decode_mount_opens.py <jsonl> --rider 9`).
    // Each of the six times it gets on, its pawn's block changes three
    // members of the struct and no others -- `InteractableZoneID` to 2,
    // `bClientLerpToAttachment` and `bAttachParentValid` to 1 (pkts 458, 1105,
    // 1832, 2321, 3090, 3859) -- and each time it gets off, the same three go
    // back to 0 (303, 598, 1437, 1981, 2617, 3400). The capture is a February
    // build; these handles and the SDK's widths read all twelve blocks to
    // their last bit. So, member by member:
    //
    //  * retail's, both ways: `InteractableZoneID` 2 getting on and 0 getting
    //    off (`kRiderZone`), and `bClientLerpToAttachment` and
    //    `bAttachParentValid` 1 getting on and 0 getting off. The zone names
    //    the mount's interaction point, whose `AttachmentAnimation` is the
    //    rider's pose (docs/mounts.md, "The riding pose after this"); it was
    //    0 here until the rider still stood on the saddle with everything
    //    else in place.
    //  * chosen here where retail sends nothing: the other nine.
    //    `bAllowAttachementToHandleControlRotation`, `bLockRollPitchOnDetach`
    //    and `bInterruptMontagesOnAttachment` are 1 as origin/feature/mounts
    //    2167af7 set them; the rest are the zero, 0.0 or None of their type.
    //    Retail's own stay whatever the rider's pawn opened with before the
    //    capture began, which the capture does not show.
    static BunchWriter attachment_state(bool attached);

    // Where the character goes when it is taken off what it rode:
    // `RepDetachmentLocation` and `RepDetachmentRotation`, replicated beside
    // `AttachmentState` on ABaseCharacter (docs/client type layout GameSystemsPlugin_
    // classes.hpp:3986-3987, both Net). They take handles 64 and 65, between
    // AttachmentState's 52..63 and StealthInfo's `bInStealth` at 66. Never
    // sent, both stood at zero, and a dismount put the rider at the world
    // origin, under the map among the creatures there (live 2026-09-23).
    // The vector is three raw doubles, the way this build writes an FVector
    // (retail's ClientSetLastDeathLocation, pawn_rpc_codec.h); the rotator
    // is SerializeCompressedShort.
    //
    // Retail sends both when a rider gets off (mount_unmounting_raptor 4.644:
    // the mount's position plus (5, -54, +197) and its yaw). Without them the
    // client also put the character down at a default spot -- in the ocean,
    // live on 2026-09-22.
    static constexpr uint64_t kRepDetachmentLocation = 64, kRepDetachmentRotation = 65;
    // The rider's capsule above the mount: retail's +197 of the (5, -54, +197) above. Where a dismount puts the
    // character down (GameServer::dismount_mount, the boat's unseat) and where a ride is saved to while it lasts
    // (the mount's move, game_server_inbound.cpp), so a relog in the saddle comes back on the same spot.
    static constexpr double kRiderSeatHeightCm = 197.0;
    static BunchWriter detachment(double x_cm, double y_cm, double z_cm, double yaw_deg);

    // Off the seat: a null attach parent and an empty socket, the engine's
    // own "not attached to anything" state.
    static BunchWriter detached();

    // Detach an attached NPC (Tumok's planted Totem Tree) from its owner's mesh socket and stand it
    // at `(x, y, z, yaw_degrees)` on the ground: ReplicatedMovement (7), RemoteRole SimulatedProxy (8 = 1),
    // AttachmentReplication cleared (9 AttachParent = 0, 10 LocationOffset = 0, 11 RelativeScale = 1,
    // 12 RotationOffset = 0, 13 AttachSocket = "None", 14 AttachComponent = 0) with no PlayerState/Controller,
    // AttachmentState cleared (52 InteractableZoneID = 0, 62 ClientLerpToAttachment = 0, 63 AttachParentValid = 0),
    // RepDetachmentLocation (64) and RepDetachmentRotation (65), and optional TransformUpdateTime (31) /
    // CurrentMovementInput (67 = 0) when `world_time > 0`.
    static BunchWriter npc_detached(double x, double y, double z, double yaw_degrees, double world_time = 0.0);

    // DUPLICATE of `detachment` + `attachment_state(false)` + `detached()` +
    // `controlled_by(controller)` above, in one block, with RemoteRole and
    // PlayerState besides. Kept only while net/game_server/ still calls it
    // (see the header).
    //
    // Off the seat again: no parent, and the game's own seating flag down, so
    // `OnRep_AttachmentState` gives the character back its collision and its
    // own movement, standing where the seat was. The character is also the
    // one being driven again, which is the mirror of the seat: RemoteRole
    // back to AutonomousProxy, its view pitch reset, and its PlayerState and
    // Controller its own again (mount_unmounting_raptor 4.644).
    //
    // `controller` and `player_state` have no `= {}` default, as `mesh`
    // below has none: gcc and clang refuse a default argument that needs
    // `Reference`'s member initializers before this class is complete, and
    // the Linux job builds with gcc. Pass `{}` for a null one.
    //
    // `remote_role`: AutonomousProxy (2, the default) for the character's own client, which drives it again; SimulatedProxy
    // (1) for the same character as another player's client draws it, which never drives anything.
    static BunchWriter unseated(double x, double y, double z, double yaw_degrees,
                                const Reference& controller, const Reference& player_state, uint8_t remote_role = 2) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kRemoteRole);
        properties.write_bits(remote_role, 3);
        properties.write_sip(kAttachParent);
        properties.write_uint64(0);
        properties.write_uint32(0);
        properties.write_uint32(0);
        // And the component it hung off, as retail clears it (4.644).
        properties.write_sip(kAttachComponent);
        write_reference(properties, {});
        properties.write_sip(kRemoteViewPitch16);
        properties.write_uint16(0);
        properties.write_sip(kPlayerState);
        write_reference(properties, player_state);
        properties.write_sip(kController);
        write_reference(properties, controller);
        // Retail's dismount resets the whole AttachmentState in handle order:
        // InteractableZoneID 52 (uint16) and bClientLerpToAttachment 62, then
        // bAttachParentValid 63 and the detachment transform.
        properties.write_sip(kInteractableZoneID);
        properties.write_uint16(0);
        properties.write_sip(kClientLerpToAttachment);
        properties.write_bit(0);
        properties.write_sip(kAttachParentValid);
        properties.write_bit(0);
        properties.write_sip(kRepDetachmentLocation);
        for (const double value : {x, y, z}) properties.write_double(value);
        properties.write_sip(kRepDetachmentRotation);
        write_compressed_rotation(properties, 0, yaw_degrees, 0);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // `UInteractableComponent::InteractionInputData`, a fixed 4-entry array
    // whose element `n`'s own fields sit at handles `30*n + <field position>`
    // (fixtures/reference trace ch 240 pkts 504-505, ComponentDefId at
    // handle 5 then this array's own handle 14 with ArrayNum 4 -- the same
    // numbering CL439850's Emberspring capture uses: docs/embersprings.md,
    // "The InteractableComponent block", bit 250 is this handle, not a leaf
    // of `InteractVisibleStateMap` as that section used to read the February
    // build's numbering). `kRiderZone` (2) is retail's own element for a
    // rider (mount_link_codec.h above); its wire order, retail's own
    // (pcaps/captures.zip movement_mounts pkts 1724 and 2986, decoded bit for
    // bit against the classes' own pak exports,
    // design generator):
    //
    //   base+6  PlayerInteractDefinition.Guid   u64, always
    //   base+8  PlayerInteractDefinition.Name   FName, only when it is not None
    //   base+13 bCanCharacterAttach             1, always
    //   base+14 AttachmentSocketName            FName
    //   base+16 bShouldHeldItemsBeHidden        1, only when true
    //   base+17 AttachmentAnimation             128-bit class NetGUID, always
    //   base+19 bDoesAttachmentRealignCamera    0, only when false
    //
    // A handle 0 ends the array's own element list. Retail's stream goes on
    // from there with `CurrentInputStates`, handle 15, and the two fast maps
    // after it, when there is an owner to key them by (`rider_interaction`,
    // below); with no owner this one has nothing else to send, so a second
    // handle 0 ends the whole property stream right after this array's own.
    static constexpr uint64_t kInteractionInputData = 14, kInteractionEntryStride = 30;
    static constexpr uint64_t kInteractionGuid = 6, kInteractionName = 8, kInteractionCanAttach = 13,
                              kInteractionSocket = 14, kInteractionHeldHidden = 16,
                              kInteractionAnimation = 17, kInteractionRealignCamera = 19;

    // `UInteractableComponent::CurrentInputStates`, handle 15: a fixed
    // 4-entry array of `FInteractionInputState { Current, Cached }`, each an
    // `EInteractionPointPermissionStates` (client type layout:
    // 6624-6634: 0 Busy, 1 Public, 2 Individual) and, only for Individual,
    // the `StateGuids` it is individual *to*. Retail's own six mount opens
    // all send it (movement_mounts pkts 1025/1663/1724/2235/2986/3761, bit
    // for bit, `tools/decode_mount_opens.py --bytes`); this server's own
    // builds did not until this fix, and still do not when there is no
    // owner GUID to key the rider's own zone by (`rider_interaction`,
    // below), where every zone stays at the constructor's default, Busy.
    // Busy fails the F press itself, at `HasInteractionPermissions` --
    // it does not hide the prompt, which a separate set of checks (distance,
    // view, angle and the `InteractVisibleStateMap` lookup `GuidBoolMapCodec`
    // carries) decides on its own (docs/mounts.md, "What decides the
    // prompt, client side").
    // Element `i`'s own commands sit at `4*i + <1..4>`, retail's own wire
    // order (movement_mounts pkts 1025/1663/1724/2235/2986/3761, all six
    // identical past the rider's own zone): Current.InteractionState (+1),
    // Current.StateGuids (+2), Cached.InteractionState (+3),
    // Cached.StateGuids (+4).
    static constexpr uint64_t kCurrentInputStates = 15, kInteractionStateStride = 4;
    static constexpr uint64_t kInteractionStateCurrent = 1, kInteractionStateCurrentGuids = 2,
                              kInteractionStateCached = 3, kInteractionStateCachedGuids = 4;
    static constexpr uint32_t kPublicInteraction = 1, kIndividualInteraction = 2;
    // The same Individual state under the enum's own full name,
    // `IndividualInteractionOnly` -- open to the players in StateGuids
    // alone, which is how retail keeps a mount's ride input its owner's.
    static constexpr uint32_t kIndividualInteractionOnly = kIndividualInteraction;

    // What the client resolves the animation class's 128-bit reference
    // against: the id `NpcEmitter::build_mount_payload` exports for it,
    // right before this component, the way retail's own open does
    // (pkts 1724 and 2986).
    struct RiderInteractionPoint {
        uint64_t guid = 0;
        std::string name;              // empty: None, not sent
        std::string socket;
        uint64_t animation_class_object_id = 0;
        bool held_items_hidden = false;
        bool realign_camera = true;
    };

    // `owner_guid` is `InteractInfo::CreatureOwnerGuid` (mount_link_codec.h
    // above), the same words `MountLinkCodec::creature_owner` sends: retail's
    // `CurrentInputStates` and both fast maps are keyed by it on every one of
    // its six mount opens. Unset: binds only `InteractionInputData`, the
    // shape every mount had while this was undecoded -- there is no owner to
    // name Individual to, or to put in a visibility map.
    static BunchWriter rider_interaction(const RiderInteractionPoint& point,
                                         const std::optional<std::array<uint32_t, 4>>& owner_guid = std::nullopt);

    // The fixed length of both arrays above, as a constant rather than a 4.
    static constexpr uint16_t kInteractionPoints = 4;
    // The Mount_Interaction player interaction definition (CacheDB record):
    // the PlayerInteractDefinition.Guid every mount class's rider point
    // carries (design/mount-classes.json `rider_guid`).
    static constexpr uint64_t kMountInteractionDefinition = 0x62e29ce95678ULL;
    // How many net fields `UInteractableComponent`'s class cache numbers:
    // the maximum a custom-delta field or an RPC's field index on this
    // component is written against with `SerializeInt` (the mount's
    // `ClientSideHandleInteractionAnimation` is field 15, its first net
    // function). `GuidBoolMapCodec::kFieldMax` counts the same class as 19;
    // SerializeInt writes 9, 10 and 15 in the same four bits under either
    // maximum, so the two have never disagreed on the wire, but one of them
    // is off by one.
    static constexpr uint32_t kInteractableFields = 20;

    // DUPLICATE of `rider_interaction(point, owner)` above for the rider's
    // own zone, addressed to the component: the same bits as
    // `write_subobject_rep_layout_block(component, rider_interaction({
    // kMountInteractionDefinition, "Mount_Interaction", socket,
    // rider_anim_class.object_id}, owner))`, which test_mount_codecs.cpp
    // checks. Kept only while net/game_server/ still calls it (see the
    // header).
    //
    // The mount's UInteractableComponent, as retail's summon open carries it
    // (mount_summon_raptor #206, bits 10429..11549): what the Mount prompt
    // offers and what the rider sits in. The component fills these only on
    // the server (its BeginPlay needs authority), so without them the client
    // has four empty inputs: no prompt, and a rider animation class of none,
    // which is why a rider stood.
    //
    //   14 InteractionInputData   TArray<FInteractionPoint>, 4 elements, each
    //                             30 handles; element 2 is 'Mount_Interaction':
    //                             6 PlayerInteractDefinition.Guid, 8 .Name,
    //                             13 bCanCharacterAttach, 14 AttachmentSocketName,
    //                             17 AttachmentAnimation (the rider's AnimBP)
    //   15 CurrentInputStates     TArray, 4 handles per element, the state
    //                             first (EInteractionPointPermissionStates, 4 bits)
    //
    // The two state maps before them are custom delta and take handles 12
    // and 13 without a command; retail's own block numbers the array 14.
    //
    // `owner` is the owning character's FGuid (A..D): the ride input is open
    // to it alone, and visible and usable for it -- retail's
    // CurrentInputStates[zone] IndividualInteractionOnly with StateGuids
    // [owner], and both state maps {zone: {owner: true}}.
    static BunchWriter interaction_block(const Reference& component, const Reference& rider_anim_class,
                                         uint16_t zone, const std::string& socket, const Guid& owner) {
        if (!component.object_id) throw std::invalid_argument("InteractableComponent GUID must be set");
        if (zone >= kInteractionPoints) throw std::invalid_argument("Interaction zone out of range");
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kInteractionInputData);
        properties.write_uint16(kInteractionPoints);
        const uint64_t point = zone * kInteractionEntryStride;
        properties.write_sip(point + kInteractionGuid);
        properties.write_uint64(kMountInteractionDefinition);
        properties.write_sip(point + kInteractionName);
        properties.write_fname_string("Mount_Interaction");
        properties.write_sip(point + kInteractionCanAttach);
        properties.write_bit(1);
        properties.write_sip(point + kInteractionSocket);
        properties.write_fname_string(socket);
        properties.write_sip(point + kInteractionAnimation);
        write_reference(properties, rider_anim_class);
        properties.write_sip(0);          // end of the array
        properties.write_sip(kCurrentInputStates);
        properties.write_uint16(kInteractionPoints);
        // Per element: 1 Current, 2 StateGuids, 3 Cached, 4 CachedStateGuids.
        const auto guid_array = [&](uint64_t handle) {
            properties.write_sip(handle);
            properties.write_uint16(1);
            for (uint64_t word = 0; word < 4; ++word) {
                properties.write_sip(word + 1);
                properties.write_uint32(owner[word]);
            }
            properties.write_sip(0);      // end of the array
        };
        for (uint64_t element = 0; element < kInteractionPoints; ++element) {
            const uint64_t base = element * kInteractionStateStride;
            if (element != zone) {
                properties.write_sip(base + kInteractionStateCurrent);
                properties.write_bits(kPublicInteraction, 4);
                continue;
            }
            properties.write_sip(base + kInteractionStateCurrent);
            properties.write_bits(kIndividualInteractionOnly, 4);
            guid_array(base + kInteractionStateCurrentGuids);
            properties.write_sip(base + kInteractionStateCached);
            properties.write_bits(kIndividualInteractionOnly, 4);
            guid_array(base + kInteractionStateCachedGuids);
        }
        properties.write_sip(0);          // end of the array
        properties.write_sip(0);          // end of the changed handles
        // The two state maps, as retail's open carries them: identical, 417
        // bits each (mount_summon_raptor #206).
        for (const auto field : {GuidBoolMapCodec::kInteractVisibleStateMap,
                                 GuidBoolMapCodec::kInteractGameplayStateMap}) {
            const auto map = zone_owner_map(zone, owner);
            properties.write_serialize_int(field, kInteractableFields);
            properties.write_sip(map.bit_pos());
            properties.write_bit_range(map.data(), 0, map.bit_pos());
        }
        return subobject(component, properties);
    }

    // FMapint64FGuidToBoolWrapper's first delta: one element, zone -> {owner:
    // true}. [1][ArrayReplicationKey 2][BaseReplicationKey 0][NumDeletes 0]
    // [NumChanged 1][ElementID 1][int64 zone][u32 1][FGuid][u32 1] -- 417 bits.
    // The payload `GuidBoolMapCodec::write_guid_bool_map(field,
    // kLiveArrayKey, zone, {owner})` frames, bit for bit (test_mount_codecs).
    static BunchWriter zone_owner_map(uint16_t zone, const Guid& owner) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint32(2);              // ArrayReplicationKey
        out.write_uint32(0);              // BaseReplicationKey
        out.write_uint32(0);              // deleted
        out.write_uint32(1);              // changed
        out.write_uint32(1);              // its ReplicationID
        out.write_uint64(zone);           // the key
        out.write_uint32(1);              // one player in the inner map
        for (const auto word : owner) out.write_uint32(word);
        out.write_uint32(1);              // true
        return out;
    }

    // The ride input while someone is on it: retail closes it (state 0, no
    // guids) at mount-up and opens it again for the owner at dismount, so a
    // mount that already carries a rider offers nobody the Mount prompt.
    // One element of `CurrentInputStates` changed, where `rider_interaction`
    // above writes the whole array at the open.
    static BunchWriter interaction_state(const Reference& component, uint16_t zone, uint8_t state,
                                         const std::optional<Guid>& allowed = std::nullopt) {
        if (zone >= kInteractionPoints) throw std::invalid_argument("Interaction zone out of range");
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kCurrentInputStates);
        properties.write_uint16(kInteractionPoints);
        const uint64_t base = zone * kInteractionStateStride;
        properties.write_sip(base + kInteractionStateCurrent);
        properties.write_bits(state, 4);
        properties.write_sip(base + kInteractionStateCurrentGuids);
        properties.write_uint16(allowed ? 1 : 0);
        if (allowed)
            for (uint64_t word = 0; word < 4; ++word) {
                properties.write_sip(word + 1);
                properties.write_uint32((*allowed)[word]);
            }
        properties.write_sip(0);          // end of the guid array
        properties.write_sip(0);          // end of the input states
        properties.write_sip(0);          // end of the changed handles
        return subobject(component, properties);
    }

    // `mesh` is the mount's own `CharacterMesh0`, exported in its own bunch
    // right before this one (NpcEmitter::mount_mesh_export); a null
    // reference leaves the client to fall back to the mount's root
    // component, per protocol-ref (protocol notes).
    static BunchWriter seated_on(uint64_t mount_object_id, uint32_t server_id, uint32_t randomizer,
                                 const Reference& mesh, const std::string& socket, double scale = 1.0);

    // DUPLICATE of the seat above as three blocks -- `seated_on(id, sid, rnd,
    // mesh, socket)`, `attachment_state(true)` (zone 2 and the lerp) and
    // `unpossessed()` (Controller) -- in one, with RemoteRole and PlayerState
    // besides and a scale other than 1. Kept only while net/game_server/
    // still calls it (see the header). Told apart from the other overload by
    // its fourth argument, the socket.
    //
    // `mesh` is the mount's CharacterMesh0 (zero leaves AttachComponent out;
    // pass `{}`, there is no default -- `unseated` says why) and `zone` the
    // InteractableComponent input the rider came in by (zero leaves the zone
    // and the lerp out): the client takes the rider's animation class from
    // that input's AttachmentAnimation.
    //
    // Retail's own seat block names no offsets and no socket
    // (mount_mounting_raptor 3.584) -- and that is not the same as saying a
    // rider does not need them. A rep-layout stream carries only what
    // CHANGED, and retail's player had been seated before in that session, so
    // its FRepAttachment members already held these values and were not sent
    // again. Ours has never been told them, and an unwritten RelativeScale3D
    // reads as (0, 0, 0): the rider is on the seat at zero size, which is a
    // character that has simply vanished. Live, 2026-09-23, from taking them
    // out for one build.
    //
    // What retail does write beside the attachment is that the rider is no
    // longer the one being driven: RemoteRole down to SimulatedProxy, and its
    // PlayerState and Controller cleared (ReplicatedMovementMode, which it
    // writes as well, is left out: `kReplicatedMovementMode` above says why).
    static BunchWriter seated_on(uint64_t mount_object_id, uint32_t server_id, uint32_t randomizer,
                                 const std::string& socket, const Reference& mesh, uint16_t zone = 0,
                                 double scale = 1.0) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kRemoteRole);
        properties.write_bits(1, 3);      // ROLE_SimulatedProxy
        properties.write_sip(kAttachParent);
        properties.write_uint64(mount_object_id);
        properties.write_uint32(server_id);
        properties.write_uint32(randomizer);
        properties.write_sip(kLocationOffset);
        write_packed_vector(properties, 0, 0, 0);
        properties.write_sip(kRelativeScale);
        write_packed_vector(properties, scale, scale, scale);
        properties.write_sip(kRotationOffset);
        write_compressed_rotation(properties, 0, 0, 0);
        properties.write_sip(kAttachSocket);
        properties.write_fname_string(socket);
        if (mesh.object_id) {
            properties.write_sip(kAttachComponent);
            write_reference(properties, mesh);
        }
        properties.write_sip(kPlayerState);
        write_reference(properties, {});
        properties.write_sip(kController);
        write_reference(properties, {});
        if (zone) {
            properties.write_sip(kInteractableZoneID);
            properties.write_uint16(zone);
            properties.write_sip(kClientLerpToAttachment);
            properties.write_bit(1);
        }
        // Handles travel in ascending order, so the game's own seating flag
        // goes last.
        properties.write_sip(kAttachParentValid);
        properties.write_bit(1);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // Where a creature is and what it is doing, as this client's FRepMovement
    // carries it. Not stock UE's: its rep layout puts FOUR flag bits first,
    // quantizes the location to a hundredth of a centimetre, takes a rotator
    // of one byte per axis rather than two, gives the velocity in whole
    // centimetres a second, and ends with a bit saying whether an
    // acceleration follows (the live handle table, decoded 2026-09-23).
    //
    // Retail sends this beside the server's own clock (handle 31) whenever it
    // moves a creature, and `CurrentMovementInput` (67) with it: that is what
    // tells the client's animation blueprint whether the creature is trying
    // to move. A mount left standing with a stale velocity and a movement
    // input still set runs on the spot.
    //
    // Bit for bit what `NpcEmitter::movement_update(x, y, z, yaw, vx, vy, vz,
    // false, float(world_time), movement_input)` writes for a creature
    // (net/npc/npc_emitter.h, pinned against the retail guard's updates) --
    // compared on retail's mount block below and four others, standing and
    // moving, when the two came together. That one is the creature encoder
    // the server keeps; a caller in net/ that can reach it should use it,
    // and this one goes when nothing calls it any more. It is pinned against
    // a retail mount's own block (test_mount_codecs.cpp), which then pins
    // movement_update as well.
    static constexpr uint64_t kReplicatedMovement = 7, kTransformUpdateTime = 31,
                              kCurrentMovementInput = 67;
    static BunchWriter moving(double x, double y, double z, double yaw_degrees,
                              double vx, double vy, double vz, double world_time,
                              uint8_t movement_input) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kReplicatedMovement);
        properties.write_bits(0, 4);      // not asleep, not physics-replicated
        write_packed_vector(properties, x, y, z, 100.0, 1);
        write_byte_rotation(properties, 0, yaw_degrees, 0);
        write_packed_vector(properties, vx, vy, vz, 1.0, 1);
        properties.write_bit(0);          // no acceleration follows
        properties.write_sip(kTransformUpdateTime);
        properties.write_float(static_cast<float>(world_time));
        properties.write_sip(kCurrentMovementInput);
        properties.write_bits(movement_input, 4);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }
    // Standing where it was left, with nothing driving it.
    static BunchWriter standing_still(double x, double y, double z, double yaw_degrees, double world_time) {
        return moving(x, y, z, yaw_degrees, 0, 0, 0, world_time, 0);
    }

    // The mount handed to its rider's connection, or back: RemoteRole 8
    // (AutonomousProxy 2, SimulatedProxy 1), Owner 15, PlayerState 21 and
    // Controller 22 on the mount actor -- retail's mount-up and dismount
    // (mount_mounting_raptor 3.584, mount_unmounting_raptor 4.644). Null
    // references hand it back. `owned_by` and `controlled_by` above write
    // single members of the same set.
    static BunchWriter driven_by(uint8_t remote_role, const Reference& controller, const Reference& player_state) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kRemoteRole);
        properties.write_bits(remote_role, 3);
        properties.write_sip(kOwner);
        write_reference(properties, controller);
        properties.write_sip(kPlayerState);
        write_reference(properties, player_state);
        properties.write_sip(kController);
        write_reference(properties, controller);
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // The player's own pawn as its connection's, the block that goes on the
    // pawn's channel with the login's ClientRestart
    // (GameServer::send_client_restart_native): RemoteRole AutonomousProxy
    // (2), Owner 15 the player's controller, and PlayerState 21. That is
    // `driven_by(2, ...)` without the Controller, which the client sets
    // itself when the ClientRestart that follows possesses the pawn.
    //
    // The Owner is the one a ride cannot take away. The seat clears the
    // rider's Controller and PlayerState and leaves Owner alone, as retail's
    // does, so this is what keeps the rider's server RPCs flowing while it
    // rides (`kOwner` above). The login used to send only 8 and 21, and a
    // pawn whose Owner was never set had no connection for the length of
    // every ride (live 2026-10-10: Judgment and Smite landed on nothing
    // after a creature was targeted from the saddle). In UE a server's Possess sets the pawn's Owner to
    // the controller, which is what retail's rider evidently carries. Bit
    // for bit, these are the three members retail's possessed mount gets on
    // the same handles (movement_mounts pkt 1102, body [41, 324):
    // test_mount_link_codec pins them).
    static BunchWriter possessed_pawn(const Reference& controller, const Reference& player_state) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kRemoteRole);
        properties.write_bits(2, 3);      // ROLE_AutonomousProxy
        properties.write_sip(kOwner);
        write_reference(properties, controller);
        properties.write_sip(kPlayerState);
        write_reference(properties, player_state);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // ---- what a summoned mount is, beyond its class -------------------------
    //
    // Retail's summon open carries these beside the interaction data; without
    // them the mount has no identity, no faction standing, no health bar and
    // no summon or dissolve effect (mount_summon_raptor 3.375, decoded in the
    // 2026-09-23 structure audit).

    // UNpcInfo, the mount's BaseCharacterInfo: its own FGuid (3-6), the name of
    // whoever summoned it (9) and the server it belongs to (12). Retail writes
    // no CharacterName for a mount -- the nameplate reads the owner's name.
    // `level`, when given, is written as BaseCharacterInfo's Level, handle 13, an int32 after ServerId: what retail
    // writes on a mount a cosmetic dresses, whose class's own level is not its item's (tank_mounts_20260212_142505
    // pkt 73: Mount_Grounded_TimelessTerrapin_0, a level 25 class, opened over the level 1 Ram with Level 1). A
    // plain mount's open leaves it to the class (mount_summon_raptor pkt 207 has none).
    static constexpr uint64_t kCharacterLevel = 13;
    static BunchWriter creature_identity(const Reference& info, const Guid& own_guid,
                                         const std::string& owner_name, int32_t server_id,
                                         std::optional<int32_t> level = std::nullopt) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        for (uint64_t word = 0; word < 4; ++word) {
            properties.write_sip(3 + word);
            properties.write_uint32(own_guid[word]);
        }
        properties.write_sip(9);          // CreatureOwnerName
        properties.write_fstring_ansi(owner_name);
        properties.write_sip(12);         // ServerId
        properties.write_int32(server_id);
        if (level) {
            properties.write_sip(kCharacterLevel);
            properties.write_int32(*level);
        }
        properties.write_sip(0);
        return subobject(info, properties);
    }

    // UNPCCombatInfo on a summoned creature: alive, and which alignment context
    // it answers to. `invulnerable` is what retail sets while a mount
    // dissolves, so a mount walking away cannot be attacked.
    static constexpr uint64_t kIsDead = 5, kInvulnerable = 12, kNotTargetable = 18,
                              kAlignmentContext = 19;
    static constexpr uint64_t kMountAlignmentContext = 0x5429e4633c0c0000ULL;
    static BunchWriter creature_combat(const Reference& combat_info, bool dead, bool invulnerable,
                                       bool not_targetable, uint64_t alignment_context) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kIsDead);
        properties.write_bit(dead);
        if (invulnerable || not_targetable) {
            properties.write_sip(kInvulnerable);
            properties.write_bit(invulnerable);
            properties.write_sip(kNotTargetable);
            properties.write_bit(not_targetable);
        }
        if (alignment_context) {
            properties.write_sip(kAlignmentContext);
            properties.write_uint64(alignment_context);
        }
        properties.write_sip(0);
        return subobject(combat_info, properties);
    }

    // The creature's targets: `ActiveTargets` (handle 7 of NPCCombatInfo,
    // read off the live RepLayout, docs/abilities.md "The death is a separate
    // signal"), an `FActiveTargets` = TArray<TWeakObjectPtr<ABaseCharacter>>
    // (client type layout) with one entry per
    // EActiveTargetSlot after None: [0] Offensive, [1] Defensive (:1735).
    // Retail's other-player opens carry the two entries
    // (docs/game/re/other-player-layout.json:8149). A projectile's
    // PrefersActiveTargets discovery reads these first (client protocol-ref
    // -> protocol-ref, CombatInfo + 0x120), before the use's own Targets; a
    // zero object id is a null entry. Written as `combat_pets` writes an
    // array: raw u16 count, element handle index + 1, 0 ends the array.
    static constexpr uint64_t kActiveTargets = 7;
    static BunchWriter active_targets(const Reference& combat_info, const Reference& offensive,
                                      const Reference& defensive) {
        return subobject(combat_info, active_targets(offensive, defensive));
    }
    // The property stream alone.
    static BunchWriter active_targets(const Reference& offensive, const Reference& defensive) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kActiveTargets);
        properties.write_uint16(2);
        properties.write_sip(1);      // [0] Offensive
        write_reference(properties, offensive);
        properties.write_sip(2);      // [1] Defensive
        write_reference(properties, defensive);
        properties.write_sip(0);      // end of the array
        properties.write_sip(0);      // end of the changed handles
        return properties;
    }

    // UMountComponent: which item instance summoned this mount (5-8,
    // `kItemInstanceGuid` above), and the two flags its appear and dissolve
    // effects hang off -- bIsSummoning 10, which retail clears 0.47 s after
    // the open, and bIsDesummoning 9, which it sets for the 3.1 s a
    // dismissed mount spends walking away. DissolveTimer (11) rides with
    // them.
    //
    // `mount_summoning` writes the item instance's words as a block of its
    // own. A mount whose open already carries them (`summoned_from`, in the
    // mount component's block of NpcEmitter::build_mount_payload) needs only
    // the flag and the timer on top, not the words a second time.
    //
    // `mule_storage_state`, a crate mule's MuleStorageState (12,
    // SaddleBagCodec): only for a mule summoned with a crate in a saddle bag,
    // after DissolveTimer, where retail's own whole block of a loaded mule
    // has it (trading.zip metalworking_crates_by_mule pkt3861, h12 = 2).
    // Unset or Empty (0, the default) writes nothing more: every other
    // mount's block is the same bits as before.
    //
    // `original_class`, OriginalMountClass (4): see kOriginalMountClass.
    static constexpr uint64_t kIsDesummoning = 9, kIsSummoning = 10, kDissolveTimer = 11, kMuleStorageState = 12;
    static BunchWriter mount_summoning(const Reference& mount_component, const Guid& item_instance,
                                       float dissolve_timer, std::optional<uint8_t> mule_storage_state = std::nullopt,
                                       std::optional<Reference> original_class = std::nullopt) {
        BunchWriter properties;
        properties.write_bit(0);
        // A mount a cosmetic dresses as another class: the real mount's class, as retail writes it. Unset writes
        // nothing, so a plain mount's block is the bits it always was.
        if (original_class) {
            properties.write_sip(kOriginalMountClass);
            write_reference(properties, *original_class);
        }
        for (uint64_t word = 0; word < 4; ++word) {
            properties.write_sip(kItemInstanceGuid + word);
            properties.write_uint32(item_instance[word]);
        }
        properties.write_sip(kIsSummoning);
        properties.write_bit(1);
        properties.write_sip(kDissolveTimer);
        properties.write_float(dissolve_timer);
        if (mule_storage_state && *mule_storage_state) {
            properties.write_sip(kMuleStorageState);
            properties.write_bits(*mule_storage_state, 2);
        }
        properties.write_sip(0);
        return subobject(mount_component, properties);
    }
    // `UMountComponent::OriginalMountClass` (handle 4), sent in its own reliable bunch AFTER the mount open finishes.
    // UActorChannel::ProcessBunch runs FObjectReplicator::CallRepNotifies (protocol-ref) BEFORE Actor->PostNetInit
    // (protocol-ref) / UMountComponent::BeginPlay (protocol-ref), so handle 4 inside the initial open fires
    // OnRep_OriginalMountClass (protocol-ref) while BaseCharacterMount (+0x118) is still NULL and silently aborts
    // (while latching the REPNOTIFY_OnChanged value); ABaseCharacter::BeginPlay (protocol-ref) gates
    // ApplyOriginalMountData (protocol-ref) on HasAuthority(). Sending handle 4 in a follow-up bunch transitions
    // nullptr -> real class after BeginPlay has populated BaseCharacterMount.
    static BunchWriter original_mount_class(const Reference& mount_component, const Reference& original_class) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kOriginalMountClass);
        write_reference(properties, original_class);
        properties.write_sip(0);
        return subobject(mount_component, properties);
    }
    // The flag on its own: summoning done, or dissolving over.
    static BunchWriter mount_flag(const Reference& mount_component, uint64_t handle, bool value) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(handle);
        properties.write_bit(value);
        properties.write_sip(0);
        return subobject(mount_component, properties);
    }
    // Dismissed: the mount stops whatever it was doing and walks away
    // dissolving (mount_dismiss_raptor 2.370, handles 3, 9 and 11).
    static constexpr uint64_t kIsPerformingSpecialAction = 3;
    static BunchWriter mount_dissolving(const Reference& mount_component, float dissolve_timer) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kIsPerformingSpecialAction);
        properties.write_bit(0);
        properties.write_sip(kIsDesummoning);
        properties.write_bit(1);
        properties.write_sip(kDissolveTimer);
        properties.write_float(dissolve_timer);
        properties.write_sip(0);
        return subobject(mount_component, properties);
    }

    // What retail's controller carries while its player rides: the controller
    // itself is attached to the mount and its Pawn names the mount (handles 9,
    // 12, 14 and 20 -- mount_mounting_raptor 3.583). A null `parent` and
    // `component` with the player's own pawn hands it back (4.644).
    static constexpr uint64_t kControllerPawn = 20;
    static BunchWriter controller_drives(const Reference& parent, const Reference& component,
                                         const Reference& pawn) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kAttachParent);
        write_reference(properties, parent);
        properties.write_sip(kRotationOffset);
        write_compressed_rotation(properties, 0, 0, 0);
        properties.write_sip(kAttachComponent);
        write_reference(properties, component);
        properties.write_sip(kControllerPawn);
        write_reference(properties, pawn);
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // How long a re-summon is refused for, on the controller: retail stamps a
    // world time about a second out when a mount is dismissed
    // (mount_dismiss_raptor 2.370, 648900.1875 against a world clock then
    // reading 648899.19).
    //
    // The clock is the one `GetServerWorldTimeSeconds()` resolves to -- the
    // game state's ReplicatedWorldTimeSeconds, which the server already sends
    // (protocol/emit/world_clock_codec.h) -- and not the ability component's.
    static constexpr uint64_t kSummonCooldownTimer = 52;
    static BunchWriter summon_cooldown(double world_time) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kSummonCooldownTimer);
        properties.write_float(static_cast<float>(world_time));
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }

    // The next two are general rep-layout encoders rather than anything to
    // do with mounts -- an FRepAttachment is an FRepAttachment wherever it
    // appears -- so they are reachable. `LingeringEffectCodec` needs both to
    // attach a field to the character it belongs to.

    // FVector_NetQuantize100, as FRepAttachment's offsets are declared: the
    // same packed form the actor spawn uses (net/npc/npc_emitter.cpp), at a
    // hundredth instead of a tenth, and at least twenty-four bits a
    // component. Defined in mount_link_codec.cpp.
    static void write_packed_vector(BunchWriter& out, double x, double y, double z);
    // The same at another `scale` and `minimum`: `scale` is 1 for the
    // quantities this client keeps whole, which is what an FRepMovement's
    // velocity is. `minimum` is the narrowest the component may be. An
    // FRepAttachment offset keeps the twenty-four the actor spawn uses (the
    // overload above, which is this at 100 and 24); an FRepMovement takes
    // whatever the value needs, which is what retail writes -- a standing
    // creature's velocity goes out one bit wide.
    static void write_packed_vector(BunchWriter& out, double x, double y, double z, double scale,
                                    int minimum = 24) {
        const int64_t values[3] = {std::llround(x * scale), std::llround(y * scale), std::llround(z * scale)};
        int bits = minimum;
        for (const auto value : values)
            while (value < -(int64_t(1) << (bits - 1)) || value >= (int64_t(1) << (bits - 1))) ++bits;
        out.write_bits(static_cast<uint64_t>(bits) | 0x40u, 7);
        const uint64_t mask = (uint64_t(1) << bits) - 1;
        for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, bits);
    }
    // FRotator::SerializeCompressedShort: a flag bit per axis, the 16-bit
    // angle only when it is not zero. Defined in mount_link_codec.cpp.
    static void write_compressed_rotation(BunchWriter& out, double pitch, double yaw, double roll);

private:
    // Four u32 commands, `words[i]` at handle `first + i`, then a
    // terminator (`SIP 0`): what both an FGuid property (`guid_words`,
    // below) and a nested array element's own GUID (`guid_command_words`)
    // write. They differ only in the checksum bit a standalone property
    // stream needs, which `guid_words` adds itself, and in `first`, always 1
    // for a nested element.
    static void write_guid_commands(BunchWriter& out, uint64_t first, const std::array<uint32_t, 4>& words);
    // `CurrentInputStates[zone].{Current,Cached}.StateGuids`: an FGuid as
    // four u32 commands at handles 1..4 *within the nested array element*,
    // not `guid_words`' own standalone property stream -- no checksum bit,
    // and the array's own terminator right after, the way retail's six mount
    // opens close each StateGuids list (movement_mounts, ic_dec.py).
    static void guid_command_words(BunchWriter& out, const std::array<uint32_t, 4>& words);
    // An FGuid property, one uint32 command per word from `first` on.
    static BunchWriter guid_words(uint64_t first, const std::array<uint32_t, 4>& words);
    static void write_reference(BunchWriter& out, const Reference& reference);
    // One property stream addressed to a stably named component of an
    // actor, exported with it: `write_subobject_rep_layout_block`'s header,
    // refused for a component with no GUID.
    static BunchWriter subobject(const Reference& component, const BunchWriter& properties) {
        if (!component.object_id) throw std::invalid_argument("Component GUID must be set");
        return write_subobject_rep_layout_block({component.object_id, component.server_id, component.randomizer},
                                                properties);
    }
    // The same shape as `write_compressed_rotation` at a byte per axis, which
    // is what this client's FRepMovement takes: a flag bit, and 256 steps of
    // a turn only when the angle is not zero.
    static void write_byte_rotation(BunchWriter& out, double pitch, double yaw, double roll) {
        for (const double degrees : {pitch, yaw, roll}) {
            const auto compressed = static_cast<uint8_t>(
                std::llround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) * 256.0 / 360.0) & 0xFF);
            out.write_bit(compressed != 0);
            if (compressed) out.write_bits(compressed, 8);
        }
    }
    static BunchWriter component(uint64_t interact_info_guid, uint64_t handle, uint64_t object_id,
                                 uint32_t server_id, uint32_t randomizer);
};

}  // namespace aoc::protocol::emit
