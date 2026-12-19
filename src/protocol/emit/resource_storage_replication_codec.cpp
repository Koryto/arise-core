// Holds the bodies moved out of resource_storage_replication_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/resource_storage_replication_codec.h"

#include <memory>
#include <stdexcept>
#include <utility>

namespace aoc::protocol::emit {

namespace {
// The package every class of this family is exported under, the only place it is built: a path and a checksum (flags byte 0x05, as captured), the checksum's value 0 following.
std::unique_ptr<ExportEntry> bags_package() {
    ExportEntry package = ExportEntry::asset(ResourceStorageReplicationCodec::kPackageGuid, ResourceStorageReplicationCodec::kPackagePath);
    package.has_checksum = true;
    return std::make_unique<ExportEntry>(std::move(package));
}
}  // namespace

ExportEntry ResourceStorageReplicationCodec::class_export() {
        auto entry = ExportEntry::asset(kClassGuid, kClassName, kClassChecksum);
        entry.outer = bags_package();
        return entry;
}

ExportEntry ResourceStorageReplicationCodec::component_class_export(uint64_t class_guid, const char* name, bool no_load) {
        auto entry = ExportEntry::asset(class_guid, name, 0, no_load);
        entry.outer = bags_package();
        return entry;
}

void ResourceStorageReplicationCodec::write_stack_modifiers(BunchWriter& out, const std::vector<StackModifier>& modifiers) {
        if (modifiers.size() > 0xffff) throw std::invalid_argument("Too many stack modifiers");
        if (modifiers.empty()) return;
        out.write_sip(kStorageMaxStackSizeModifiers);
        out.write_uint16(static_cast<uint16_t>(modifiers.size()));
        for (size_t i = 0; i < modifiers.size(); ++i) {
            if (modifiers[i].tag.empty()) throw std::invalid_argument("Stack modifier without a tag");
            const auto first = static_cast<uint64_t>(i * kCommandsPerModifier + 1);
            out.write_sip(first);
            out.write_fname_string(modifiers[i].tag);
            out.write_sip(first + 1);
            out.write_bits(modifiers[i].multiply ? 1u : 0u, kActionBits);
            out.write_sip(first + 2);
            out.write_float(modifiers[i].value);
        }
        out.write_sip(0);
}

BunchWriter ResourceStorageReplicationCodec::creation_properties(Location location, const std::vector<StackModifier>& modifiers) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kItemLocationType);
        out.write_bits(static_cast<uint8_t>(location), kLocationBits);
        write_stack_modifiers(out, modifiers);
        out.write_sip(0);
        return out;
}

BunchWriter ResourceStorageReplicationCodec::destroy_block(const FIntrepidNetworkGUID& component) {
        if (!component.ObjectId || (component.ObjectId & 1)) throw std::invalid_argument("Component GUID must be a dynamic (even) NetGUID");
        BunchWriter out;
        out.write_bit(0); out.write_bit(0);
        write_intrepid_guid(out, component);
        out.write_bit(0); out.write_bit(1);
        out.write_uint8(0);
        return out;
}

BunchWriter ResourceStorageReplicationCodec::destroy_block(uint64_t component_guid) {
        return destroy_block(FIntrepidNetworkGUID{component_guid, 0, 0});
}

BunchWriter ResourceStorageReplicationCodec::creation_block(uint64_t component_guid, Location location, const std::vector<StackModifier>& modifiers) {
        if (!component_guid || (component_guid & 1)) throw std::invalid_argument("Component GUID must be a dynamic (even) NetGUID");
        const auto properties = creation_properties(location, modifiers);
        BunchWriter out;
        out.write_bit(1); out.write_bit(0);
        write_intrepid_guid(out, {component_guid, 0, 0});
        out.write_bit(0); out.write_bit(0);
        write_intrepid_guid(out, {kClassGuid, 0, 0});
        out.write_bit(1);
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
}

}  // namespace aoc::protocol::emit
