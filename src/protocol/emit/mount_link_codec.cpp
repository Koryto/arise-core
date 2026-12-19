// Holds the bodies moved out of mount_link_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/mount_link_codec.h"

#include <cmath>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter MountLinkCodec::mounted(uint64_t interact_info_guid, uint64_t mount_object_id, uint32_t server_id,
                                   uint32_t randomizer) {
        return component(interact_info_guid, kMountPtr, mount_object_id, server_id, randomizer);
}

BunchWriter MountLinkCodec::creature_owner(const std::array<uint32_t, 4>& owner) {
        return guid_words(kCreatureOwnerGuid, owner);
}

BunchWriter MountLinkCodec::summoned_from(const std::array<uint32_t, 4>& item_instance) {
        return guid_words(kItemInstanceGuid, item_instance);
}

BunchWriter MountLinkCodec::owned_by(uint64_t controller_object_id, uint32_t server_id, uint32_t randomizer) {
        BunchWriter properties;
        properties.write_bit(0);
        properties.write_sip(kOwner);
        properties.write_uint64(controller_object_id);
        properties.write_uint32(server_id);
        properties.write_uint32(randomizer);
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::controls_external(const Reference& original, const Reference& external) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kControllersOriginalPawn);
        write_reference(properties, original);
        properties.write_sip(kControlledExternalPawn);
        write_reference(properties, external);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::controlled_by(uint64_t controller_object_id, uint32_t server_id, uint32_t randomizer) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kController);
        properties.write_uint64(controller_object_id);
        properties.write_uint32(server_id);
        properties.write_uint32(randomizer);
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::attachment_state(bool attached) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kInteractableZoneID);
        properties.write_bits(attached ? kRiderZone : 0, 16);   // a uint16, as the SDK has it
        properties.write_sip(kGrabCamera);
        properties.write_bit(0);
        properties.write_sip(kUseCameraLag);
        properties.write_bit(0);
        properties.write_sip(kCameraLag);
        properties.write_uint32(0);       // float 0.0
        properties.write_sip(kAttachmentControlRotation);
        properties.write_bit(1);          // chosen: the mount steers the view
        properties.write_sip(kLockRollPitchOnDetach);
        properties.write_bit(1);          // chosen: dismount upright
        properties.write_sip(kFaceTowardDetachTarget);
        properties.write_bit(0);
        properties.write_sip(kCameraSocketName);
        properties.write_fname_string("None");
        properties.write_sip(kCameraBlendTime);
        properties.write_uint32(0);       // float 0.0
        properties.write_sip(kInterruptMontages);
        properties.write_bit(1);          // chosen
        properties.write_sip(kClientLerpToAttachment);
        properties.write_bit(attached);   // retail's, both ways: slide into the seat rather than snap
        properties.write_sip(kAttachParentValid);
        properties.write_bit(attached);   // retail's, both ways
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::detachment(double x_cm, double y_cm, double z_cm, double yaw_deg) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kRepDetachmentLocation);
        for (const double axis : {x_cm, y_cm, z_cm}) properties.write_double(axis);
        properties.write_sip(kRepDetachmentRotation);
        write_compressed_rotation(properties, 0.0, yaw_deg, 0.0);
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::detached() {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kAttachParent);
        properties.write_uint64(0);
        properties.write_uint32(0);
        properties.write_uint32(0);
        properties.write_sip(kLocationOffset);
        write_packed_vector(properties, 0, 0, 0);
        properties.write_sip(kRelativeScale);
        write_packed_vector(properties, 1, 1, 1);
        properties.write_sip(kRotationOffset);
        write_compressed_rotation(properties, 0, 0, 0);
        properties.write_sip(kAttachSocket);
        properties.write_fname_string("None");
        // 14 AttachComponent, null: the same "not attached to anything" as
        // the rest of this block. Retail's own get-off blocks (pkts 303,
        // 598, 1437, 1981, 2617, 3400) carry no 10, 11, 12 or 13 either --
        // just a null 9 immediately followed by a null 14.
        properties.write_sip(kAttachComponent);
        write_reference(properties, {});
        properties.write_sip(0);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::npc_detached(double x, double y, double z, double yaw_degrees, double world_time) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        // 7 ReplicatedMovement: standing still at the planted world transform.
        properties.write_sip(kReplicatedMovement);
        properties.write_bits(0, 4);      // not asleep, not physics-replicated
        write_packed_vector(properties, x, y, z, 100.0, 1);
        write_byte_rotation(properties, 0.0, yaw_degrees, 0.0);
        write_packed_vector(properties, 0.0, 0.0, 0.0, 1.0, 1);
        properties.write_bit(0);          // no acceleration follows
        // 8 RemoteRole: SimulatedProxy (1) for an NPC, with no PlayerState or Controller.
        properties.write_sip(kRemoteRole);
        properties.write_bits(1, 3);
        // 9..14 AttachmentReplication cleared (scale kept at 1 so root component is never zeroed).
        properties.write_sip(kAttachParent);
        write_reference(properties, {});
        properties.write_sip(kLocationOffset);
        write_packed_vector(properties, 0.0, 0.0, 0.0);
        properties.write_sip(kRelativeScale);
        write_packed_vector(properties, 1.0, 1.0, 1.0);
        properties.write_sip(kRotationOffset);
        write_compressed_rotation(properties, 0.0, 0.0, 0.0);
        properties.write_sip(kAttachSocket);
        properties.write_fname_string("None");
        properties.write_sip(kAttachComponent);
        write_reference(properties, {});
        if (world_time > 0.0) {
            properties.write_sip(kTransformUpdateTime);
            properties.write_float(static_cast<float>(world_time));
        }
        // 52, 62, 63 AttachmentState cleared, then 64/65 RepDetachmentLocation & Rotation.
        properties.write_sip(kInteractableZoneID);
        properties.write_uint16(0);
        properties.write_sip(kClientLerpToAttachment);
        properties.write_bit(0);
        properties.write_sip(kAttachParentValid);
        properties.write_bit(0);
        properties.write_sip(kRepDetachmentLocation);
        for (const double value : {x, y, z}) properties.write_double(value);
        properties.write_sip(kRepDetachmentRotation);
        write_compressed_rotation(properties, 0.0, yaw_degrees, 0.0);
        if (world_time > 0.0) {
            properties.write_sip(kCurrentMovementInput);
            properties.write_bits(0, 4);
        }
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

BunchWriter MountLinkCodec::rider_interaction(const RiderInteractionPoint& point,
                                             const std::optional<std::array<uint32_t, 4>>& owner_guid) {
        BunchWriter properties;
        properties.write_bit(0);  // no checksum
        properties.write_sip(kInteractionInputData);
        properties.write_bits(4, 16);  // ArrayNum: the fixed 4-entry array, retail's own width
        const uint64_t base = kRiderZone * kInteractionEntryStride;
        properties.write_sip(base + kInteractionGuid);
        properties.write_uint64(point.guid);
        if (!point.name.empty() && point.name != "None") {
            properties.write_sip(base + kInteractionName);
            properties.write_fname_string(point.name);
        }
        properties.write_sip(base + kInteractionCanAttach);
        properties.write_bit(1);
        properties.write_sip(base + kInteractionSocket);
        properties.write_fname_string(point.socket);
        if (point.held_items_hidden) {
            properties.write_sip(base + kInteractionHeldHidden);
            properties.write_bit(1);
        }
        properties.write_sip(base + kInteractionAnimation);
        write_intrepid_guid(properties, {point.animation_class_object_id, 0, 0});
        if (!point.realign_camera) {
            properties.write_sip(base + kInteractionRealignCamera);
            properties.write_bit(0);
        }
        properties.write_sip(0);  // end of the array's own element list
        if (owner_guid) {
            // CurrentInputStates: zones 0, 1 and 3 Public; the rider's own
            // zone Individual to the owner, in both Current and Cached
            // (retail's own, movement_mounts pkts 1025/1663/1724/2235/
            // 2986/3761, bit for bit).
            properties.write_sip(kCurrentInputStates);
            properties.write_bits(4, 16);  // ArrayNum, the same fixed width
            for (uint64_t zone = 0; zone < 4; ++zone) {
                const uint64_t elem = zone * kInteractionStateStride;
                properties.write_sip(elem + kInteractionStateCurrent);
                properties.write_bits(zone == kRiderZone ? kIndividualInteraction : kPublicInteraction, 4);
                if (zone != kRiderZone) continue;
                properties.write_sip(elem + kInteractionStateCurrentGuids);
                properties.write_bits(1, 16);  // StateGuids ArrayNum: the owner alone
                guid_command_words(properties, *owner_guid);
                properties.write_sip(elem + kInteractionStateCached);
                properties.write_bits(kIndividualInteraction, 4);
                properties.write_sip(elem + kInteractionStateCachedGuids);
                properties.write_bits(1, 16);
                guid_command_words(properties, *owner_guid);
            }
            properties.write_sip(0);  // end of CurrentInputStates' own element list
        }
        properties.write_sip(0);  // end of the changed handles
        if (owner_guid) {
            // The two fast maps, after the property list ends -- not a
            // property of it (GuidBoolMapCodec's own field-and-length
            // framing, protocol/emit/guid_bool_map_codec.h).
            GuidBoolMapCodec::append_guid_bool_maps(properties, kRiderZone, {*owner_guid});
        }
        return properties;
}

BunchWriter MountLinkCodec::seated_on(uint64_t mount_object_id, uint32_t server_id, uint32_t randomizer,
                                     const Reference& mesh, const std::string& socket, double scale) {
        BunchWriter properties;
        properties.write_bit(0);          // no checksum
        properties.write_sip(kAttachParent);
        properties.write_uint64(mount_object_id);
        properties.write_uint32(server_id);
        properties.write_uint32(randomizer);
        // The offsets travel with it, and they are not optional: the client
        // writes all three into the rider's root component, so an unsent
        // scale leaves the character at zero size on the seat.
        properties.write_sip(kLocationOffset);
        write_packed_vector(properties, 0, 0, 0);
        properties.write_sip(kRelativeScale);
        write_packed_vector(properties, scale, scale, scale);
        properties.write_sip(kRotationOffset);
        write_compressed_rotation(properties, 0, 0, 0);
        properties.write_sip(kAttachSocket);
        properties.write_fname_string(socket);
        // 14 AttachComponent: the mesh the rider sits on, retail's shape in
        // every get-on right after 9 (pkt 1105 body bit 313; no 10-13
        // appear in any of retail's twelve blocks).
        properties.write_sip(kAttachComponent);
        write_reference(properties, mesh);
        properties.write_sip(0);          // end of the changed handles
        BunchWriter out;
        out.write_bit(1);                 // a rep layout stream
        out.write_bit(1);                 // the channel's actor itself
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

void MountLinkCodec::write_guid_commands(BunchWriter& out, uint64_t first, const std::array<uint32_t, 4>& words) {
        for (uint32_t word = 0; word < 4; ++word) {
            out.write_sip(first + word);
            out.write_uint32(words[word]);
        }
        out.write_sip(0);
}

void MountLinkCodec::guid_command_words(BunchWriter& out, const std::array<uint32_t, 4>& words) {
        write_guid_commands(out, 1, words);
}

BunchWriter MountLinkCodec::guid_words(uint64_t first, const std::array<uint32_t, 4>& words) {
        BunchWriter out;
        out.write_bit(0);  // no checksum
        write_guid_commands(out, first, words);
        return out;
}

void MountLinkCodec::write_reference(BunchWriter& out, const Reference& reference) {
        out.write_uint64(reference.object_id);
        out.write_uint32(reference.server_id);
        out.write_uint32(reference.randomizer);
}

void MountLinkCodec::write_packed_vector(BunchWriter& out, double x, double y, double z) {
        const int64_t values[3] = {std::llround(x * 100.0), std::llround(y * 100.0), std::llround(z * 100.0)};
        int bits = 24;
        for (const auto value : values)
            while (value < -(int64_t(1) << (bits - 1)) || value >= (int64_t(1) << (bits - 1))) ++bits;
        out.write_bits(static_cast<uint64_t>(bits) | 0x40u, 7);
        const uint64_t mask = (uint64_t(1) << bits) - 1;
        for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, bits);
}

void MountLinkCodec::write_compressed_rotation(BunchWriter& out, double pitch, double yaw, double roll) {
        for (const double degrees : {pitch, yaw, roll}) {
            const auto compressed = static_cast<uint16_t>(
                std::llround(std::fmod(std::fmod(degrees, 360.0) + 360.0, 360.0) * 65536.0 / 360.0) & 0xFFFF);
            out.write_bit(compressed != 0);
            if (compressed) out.write_uint16(compressed);
        }
}

BunchWriter MountLinkCodec::component(uint64_t interact_info_guid, uint64_t handle, uint64_t object_id,
                                     uint32_t server_id, uint32_t randomizer) {
        if (!interact_info_guid) throw std::invalid_argument("InteractInfo GUID must be set");
        BunchWriter properties;
        properties.write_bit(0);      // no checksum, the property stream's first bit
        properties.write_sip(handle);
        properties.write_uint64(object_id);
        properties.write_uint32(server_id);
        properties.write_uint32(randomizer);
        properties.write_sip(0);      // end of the changed handles
        return write_subobject_rep_layout_block({interact_info_guid, 0, 0}, properties);
}

}  // namespace aoc::protocol::emit
