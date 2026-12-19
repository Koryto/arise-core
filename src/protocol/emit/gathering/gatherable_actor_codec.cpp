// Bodies moved out of gatherable_actor_codec.h.
// The gatherable actor codec keeps its declarations in the header.
#include "protocol/emit/gathering/gatherable_actor_codec.h"

#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::protocol::emit {

namespace {

// A class default object's export: its path under the GameSystemsPlugin package, the package referenced by guid alone -- the shape
// archetype_export and placeable_archetype_export share (LootPileCodec::class_export_entry exports Default__LootPile the same way).
// `checksum` 0 sets no checksum flag (package_map_exporter.h:71-84).
ExportEntry default_object_export(uint64_t cdo, std::string name, uint32_t checksum) {
    ExportEntry package_by_guid;
    package_by_guid.guid.ObjectId = GatherableActorCodec::kGameSystemsPluginObjectId;
    package_by_guid.has_path = false;
    package_by_guid.has_checksum = true;  // no checksum bytes follow when has_path=0
    ExportEntry entry = ExportEntry::asset(cdo, std::move(name), checksum);
    entry.outer = std::make_unique<ExportEntry>(std::move(package_by_guid));
    return entry;
}

// EFoliageState is Infancy 0 .. Empty 3 (client type layout): a larger value would be written
// into its 3 bits as a different state, so it is refused.
void check_foliage_state(unsigned state) {
    if (state > GatherableActorCodec::kFoliageStateMax)
        throw std::invalid_argument("FoliageState " + std::to_string(state) + " is not an EFoliageState (0 Infancy to 3 Empty)");
}

}  // namespace

ExportEntry GatherableActorCodec::archetype_export() {
    return default_object_export(kCdoObjectId, "Default__GatherableActor", kCdoChecksum);
}

ExportEntry GatherableActorCodec::placeable_archetype_export() {
    return default_object_export(kPlaceableCdoObjectId, "Default__PlaceableGatherableActor", /*checksum=*/0);
}

std::vector<ExportEntry> GatherableActorCodec::exports(const FIntrepidNetworkGUID& actor) {
        std::vector<ExportEntry> out;
        out.push_back(ExportEntry::subobject(ic_guid(actor), actor, "InteractableComponent", kInteractableComponentChecksum));
        return out;
}

BunchWriter GatherableActorCodec::actor_block(const GatherableActorFields& f, bool explicit_not_gathered) {
        BunchWriter body;
        body.write_bit(0);  // checksums disabled
        body.write_sip(kAuthServerIdHandle);
        body.write_uint32(f.auth_server_id);
        if (f.movement) {
            body.write_sip(ActorMovementCodec::kReplicatedMovement);
            ActorMovementCodec::write(body, *f.movement);
        }
        body.write_sip(8);
        body.write_bits(1, 3);  // RemoteRole = ROLE_SimulatedProxy
        body.write_sip(16);
        body.write_bits(4, 3);  // Role = ROLE_Authority
        body.write_sip(kDefGuidHandle);
        body.write_uint64(f.def_guid);
        // GatherableGuid: one FGuid (client type layout)
        // flattened into four u32 handles, the same shape LootPileCodec's
        // own LootPileGuid (h22-25) already writes.
        for (size_t i = 0; i < f.gatherable_guid.size(); ++i) {
            body.write_sip(kGatherableGuidHandle + static_cast<uint32_t>(i));
            body.write_uint32(f.gatherable_guid[i]);
        }
        // A growing plant (the placeable class) always writes bGathered = 0 and then FoliageState: the block the probe of 2026-10-15
        // sent and a real client took (docs/freeholds.md:851-854). The handles are written absolute and ascending, 27 then 29.
        if (explicit_not_gathered || f.foliage_state) {
            body.write_sip(kGatheredHandle);
            body.write_bit(0);
        }
        if (f.foliage_state) {
            check_foliage_state(*f.foliage_state);
            body.write_sip(kFoliageStateHandle);
            body.write_bits(*f.foliage_state, kFoliageStateBits);
        }
        body.write_sip(0);  // end of the property stream
        return wrap_actor_block(body);
}

BunchWriter GatherableActorCodec::ic_block(const GatherableActorFields& f) {
        BunchWriter body;
        body.write_bit(0);  // checksums disabled
        if (f.wake_channeling) {
            InteractableChannelCodec::write_channel_start_fields(
                body, f.wake_channeling->interacting_pawn, f.wake_channeling->channeler_guid,
                f.wake_channeling->status);
        } else if (f.respawn_clear) {
            write_respawn_clear_fields(body);
        }
        body.write_sip(kInteractionInputDataHandle);
        body.write_uint16(4);  // ArrayNum 4
        body.write_sip(6);
        body.write_uint64(f.interaction_def_id);  // [0].PlayerInteractDefinition.Guid
        body.write_sip(12);
        body.write_bits(kMountedInteractionMode, 3);  // [0].MountedInteractionMode
        body.write_sip(0);                            // end of InteractionInputData's own inner stream
        body.write_sip(kCurrentInputStatesHandle);
        body.write_uint16(4);  // ArrayNum 4
        for (const uint32_t inner : kPublicInteractionHandles) {
            body.write_sip(inner);
            body.write_bits(kInteractionStatePublicInteraction, 4);
        }
        body.write_sip(0);  // end of CurrentInputStates' own inner stream
        body.write_sip(0);  // end of the property stream
        BunchWriter out;
        const FIntrepidNetworkGUID guid = ic_guid(f.actor);
        append_component_block(out, body, guid.ObjectId, /*rep_layout=*/true, guid.ServerId, guid.Randomizer);
        return out;
}

size_t GatherableActorCodec::open_payload(const GatherableActorFields& f, BunchWriter& out, size_t* exports_end_bit,
                               bool with_exports, bool with_archetype,
                               bool explicit_not_gathered) {
        const size_t start = out.bit_pos();
        const bool placeable = f.foliage_state.has_value();  // a growing plant: the native class, not Default__GatherableActor
        if (with_exports) {
            auto entries = exports(f.actor);
            if (with_archetype) entries.insert(entries.begin(), placeable ? placeable_archetype_export() : archetype_export());
            PackageMapExporter::write_export_section(out, entries);
        }
        if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
        aoc::protocol::emit::new_actor(out, f.actor, placeable ? kPlaceableCdoObjectId : kCdoObjectId, f.x_cm, f.y_cm, f.z_cm,
                                       f.rotation_pyr_deg);
        const auto actor_content = actor_block(f, explicit_not_gathered);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
        const auto ic = ic_block(f);
        out.write_bit_range(ic.data(), 0, ic.bit_pos());
        return out.bit_pos() - start;
}

size_t GatherableActorCodec::wake_update(const FIntrepidNetworkGUID& actor, const FIntrepidNetworkGUID& interacting_pawn,
                              const std::array<uint32_t, 4>& channeler_guid, uint32_t status, BunchWriter& out) {
        const size_t start = out.bit_pos();
        BunchWriter body;
        body.write_bit(0);  // checksums disabled
        InteractableChannelCodec::write_channel_start_fields(body, interacting_pawn, channeler_guid, status);
        body.write_sip(0);  // end of the property stream
        BunchWriter ic_out;
        const FIntrepidNetworkGUID guid = ic_guid(actor);
        append_component_block(ic_out, body, guid.ObjectId, /*rep_layout=*/true, guid.ServerId, guid.Randomizer);
        out.write_bit_range(ic_out.data(), 0, ic_out.bit_pos());
        return out.bit_pos() - start;
}

size_t GatherableActorCodec::abandon_update(const FIntrepidNetworkGUID& actor, uint32_t status, BunchWriter& out) {
        const size_t start = out.bit_pos();
        BunchWriter body;
        body.write_bit(0);  // checksums disabled
        InteractableChannelCodec::write_channel_clear_fields(body, status);
        body.write_sip(0);  // end of the property stream
        BunchWriter ic_out;
        const FIntrepidNetworkGUID guid = ic_guid(actor);
        append_component_block(ic_out, body, guid.ObjectId, /*rep_layout=*/true, guid.ServerId, guid.Randomizer);
        out.write_bit_range(ic_out.data(), 0, ic_out.bit_pos());
        return out.bit_pos() - start;
}

size_t GatherableActorCodec::gathered_update(const FIntrepidNetworkGUID& actor, const FIntrepidNetworkGUID& interacting_pawn,
                                  uint32_t status, BunchWriter& out) {
        const size_t start = out.bit_pos();
        BunchWriter actor_delta;
        actor_delta.write_bit(0);  // checksums disabled
        actor_delta.write_sip(kGatheredHandle);
        actor_delta.write_bit(1);
        actor_delta.write_sip(0);  // end of the property stream
        const auto actor_content = wrap_actor_block(actor_delta);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());

        BunchWriter body;
        body.write_bit(0);  // checksums disabled
        InteractableChannelCodec::write_lock_fields(body, interacting_pawn, status, std::array{1u});
        body.write_sip(0);  // end of the property stream
        BunchWriter ic_out;
        const FIntrepidNetworkGUID guid = ic_guid(actor);
        append_component_block(ic_out, body, guid.ObjectId, /*rep_layout=*/true, guid.ServerId, guid.Randomizer);
        out.write_bit_range(ic_out.data(), 0, ic_out.bit_pos());
        return out.bit_pos() - start;
}

size_t GatherableActorCodec::respawn_update(const GatherableActorFields& f, BunchWriter& out) {
        const size_t start = out.bit_pos();
        BunchWriter actor_delta;
        actor_delta.write_bit(0);  // checksums disabled
        actor_delta.write_sip(kGatheredHandle);
        actor_delta.write_bit(0);
        actor_delta.write_sip(0);  // end of the property stream
        const auto actor_content = wrap_actor_block(actor_delta);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());

        GatherableActorFields ic_fields = f;
        ic_fields.wake_channeling.reset();
        ic_fields.respawn_clear = true;
        const auto ic = ic_block(ic_fields);
        out.write_bit_range(ic.data(), 0, ic.bit_pos());
        return out.bit_pos() - start;
}

size_t GatherableActorCodec::foliage_update(uint8_t state, BunchWriter& out) {
    check_foliage_state(state);
    const size_t start = out.bit_pos();
    BunchWriter body;
    body.write_bit(0);  // checksums disabled
    body.write_sip(kFoliageStateHandle);
    body.write_bits(state, kFoliageStateBits);
    body.write_sip(0);  // end of the property stream
    const auto block = wrap_actor_block(body);
    out.write_bit_range(block.data(), 0, block.bit_pos());
    return out.bit_pos() - start;
}

void GatherableActorCodec::write_respawn_clear_fields(BunchWriter& body) {
        body.write_sip(InteractableChannelCodec::kInputEffectStatusesHandle);
        body.write_uint16(InteractableChannelCodec::kInputEffectStatusesArrayNum);
        body.write_sip(1); body.write_uint32(kRespawnIcClearStatus);              // [0].InputEffectStatus
        body.write_sip(3); write_intrepid_guid(body, FIntrepidNetworkGUID{0, 0, 0}); // [0].InteractingPlayer
        body.write_sip(0);  // end of InputEffectStatuses' own inner stream
        body.write_sip(InteractableChannelCodec::kCanInputActivateHandle);
        body.write_uint16(4);  // ArrayNum 4
        body.write_sip(1); body.write_bit(1);  // [0] = true
        body.write_sip(0);  // end of CanInputActivate's own inner stream
}

BunchWriter GatherableActorCodec::wrap_actor_block(const BunchWriter& body) {
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);  // a rep layout stream, the channel's own actor
        out.write_sip(body.bit_pos());
        out.write_bit_range(body.data(), 0, body.bit_pos());
        return out;
}

}  // namespace aoc::protocol::emit
