// Holds the bodies moved out of foliage_state_ifa_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/gathering/foliage_state_ifa_codec.h"

#include <memory>
#include <utility>

namespace aoc::protocol::emit {

std::vector<ExportEntry> FoliageStateIfaCodec::exports() {
        ExportEntry package_with_path;
        package_with_path.guid.ObjectId = kFoliagePackageObjectId;
        package_with_path.has_path = true;
        package_with_path.has_checksum = true; // set even though the value is 0, as captured
        package_with_path.path = "/Script/Foliage";
        package_with_path.checksum = 0;

        ExportEntry package_by_guid;
        package_by_guid.guid.ObjectId = kFoliagePackageObjectId;
        package_by_guid.has_path = false;
        package_by_guid.has_checksum = true; // cosmetic: no checksum bytes follow when has_path=0

        ExportEntry cdo = ExportEntry::asset(kCdoObjectId, "Default__IntrepidStateIFA", kCdoChecksum);
        cdo.outer = std::make_unique<ExportEntry>(std::move(package_with_path));

        ExportEntry component_class = ExportEntry::asset(
            kComponentClassObjectId, "IntrepidFoliageStateComponent", kComponentClassChecksum);
        component_class.outer = std::make_unique<ExportEntry>(std::move(package_by_guid));

        std::vector<ExportEntry> out;
        out.push_back(std::move(cdo));
        out.push_back(std::move(component_class));
        return out;
}

BunchWriter FoliageStateIfaCodec::actor_block(uint32_t h1, double x_cm, double y_cm, double z_cm,
                                             const std::string& foliage_name, int32_t foliage_name_number,
                                             std::optional<double> yaw_deg) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(1);
        body.write_uint32(h1);
        body.write_sip(7);
        // FRepMovement at rest, the same shared writer LootPileCodec's actor
        // block uses (default ActorMovement/MovementQuantization: whole-cm
        // location and velocity, byte rotation, all zero -- the develop
        // ActorMovementCodec::write, not the duplicate this codec used to
        // carry, review of MR !30, finding 5).
        aoc::protocol::emit::ActorMovement movement{x_cm, y_cm, z_cm};
        movement.yaw = yaw_deg.value_or(0.0);
        aoc::protocol::emit::ActorMovementCodec::write(body, movement);
        body.write_sip(8);
        body.write_bits(1, 3); // RemoteRole = ROLE_SimulatedProxy
        body.write_sip(16);
        body.write_bits(4, 3); // Role = ROLE_Authority
        body.write_sip(19);
        body.write_fname_string(foliage_name, foliage_name_number);
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        out.write_bit(1); out.write_bit(1); // a rep layout stream, the channel's own actor
        out.write_sip(body.bit_pos());
        out.write_bit_range(body.data(), 0, body.bit_pos());
        return out;
}

BunchWriter FoliageStateIfaCodec::component(const FIntrepidNetworkGUID& guid, const FoliageComponentFields& fields) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(3);
        body.write_fname_string(fields.uuid_name, fields.uuid_number);
        body.write_sip(4);
        body.write_bit(1); // bInitialized
        body.write_sip(0); // end of the property stream
        if (fields.items) {
            BunchWriter map;
            map.write_bit(1); // the map is present
            map.write_uint32(fields.array_rep_key);
            map.write_uint32(fields.base_key);
            map.write_uint32(static_cast<uint32_t>(fields.deleted.size())); // NumDel
            map.write_uint32(static_cast<uint32_t>(fields.items->size())); // NumChg
            for (const auto id : fields.deleted) map.write_uint32(id);
            for (const auto& item : *fields.items) {
                map.write_uint32(item.rep_id);
                map.write_uint8(item.states);
                map.write_bits(item.key, 16);
            }
            body.write_bits(4, 3); // field index (IndexedStates)
            body.write_sip(map.bit_pos());
            body.write_bit_range(map.data(), 0, map.bit_pos());
        }
        BunchWriter out;
        const FIntrepidNetworkGUID class_guid{kComponentClassObjectId, 0, 0};
        append_dynamic_component_block(out, body, guid, class_guid);
        return out;
}

size_t FoliageStateIfaCodec::open_payload(const FoliageCellOpenFields& cell, BunchWriter& out, size_t* exports_end_bit,
                                         bool with_exports) {
        const size_t start = out.bit_pos();
        if (with_exports) PackageMapExporter::write_export_section(out, exports());
        if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
        new_actor(out, cell.actor, cell.x_cm, cell.y_cm, cell.z_cm, cell.yaw_deg);
        const auto actor_content = actor_block(cell.h1, cell.x_cm, cell.y_cm, cell.z_cm,
                                               cell.foliage_name, cell.foliage_name_number, cell.yaw_deg);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
        for (size_t i = 0; i < cell.components.size(); ++i) {
            const FIntrepidNetworkGUID guid{cell.actor.ObjectId + 2 * (i + 1), cell.actor.ServerId, cell.actor.Randomizer};
            const auto block = component(guid, cell.components[i]);
            out.write_bit_range(block.data(), 0, block.bit_pos());
        }
        return out.bit_pos() - start;
}

}  // namespace aoc::protocol::emit
