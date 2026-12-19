// Holds the bodies moved out of appearance_replication_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/appearance_replication_codec.h"

namespace aoc::protocol::emit {

void AppearanceReplicationCodec::write_appearance_ids(BunchWriter& out,
                                     const std::vector<world::AppearanceEntry>& entries,
                                     uint32_t handle) {
   if (entries.size() > 0xffff) throw std::invalid_argument("AppearanceIDs exceeds uint16 count");
   for (const auto& entry : entries) entry.validate();
   out.write_sip(handle);
   out.write_uint16(static_cast<uint16_t>(entries.size()));
   for (size_t i = 0; i < entries.size(); ++i) {
       out.write_sip(i + 1);
       out.write_uint64(entries[i].type_id); // TypeId is serialized before RecordGuid
       out.write_uint64(entries[i].record_guid);
       out.write_uint8(entries[i].enchantment_level);
       out.write_uint8(entries[i].equip_slot);
   }
   out.write_sip(0); // array terminator
}

BunchWriter AppearanceReplicationCodec::properties(const std::vector<world::AppearanceEntry>& entries,
                                  const world::CharacterCustomization* customization,
                                  uint32_t handle) {
   BunchWriter out;
   out.write_bit(0); // checksums disabled
   write_appearance_ids(out, entries, handle);
   // SharedAppearanceInfoId.Guid and .TypeId, the record that decides
   // which body the character wears. Its Name is handle 6 and is left
   // out: the client resolves the record from guid and type.
   if (customization && customization->shared_appearance_guid) {
       out.write_sip(kSharedAppearanceGuid);
       out.write_uint64(customization->shared_appearance_guid);
       out.write_sip(kSharedAppearanceType);
       out.write_uint64(customization->shared_appearance_type);
   }
   if (customization) {
       out.write_sip(CharacterCustomizationCodec::kHandle);
       CharacterCustomizationCodec::write_struct(out, *customization);
   }
   out.write_sip(0); // end of the property stream
   return out;
}

}  // namespace aoc::protocol::emit