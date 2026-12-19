// Holds the bodies moved out of npc_appearance_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/npc_appearance_codec.h"

namespace aoc::protocol::emit {

BunchWriter NpcAppearanceCodec::properties(uint64_t record_guid, uint64_t definition_guid,
                                            const std::vector<world::AppearanceEntry>& gear,
                                            uint32_t handle, const world::NpcLook* look) {
    BunchWriter out;
    out.write_bit(0);           // checksums disabled
    if (look) {
        if (!gear.empty()) AppearanceReplicationCodec::write_appearance_ids(out, gear);
        out.write_sip(AppearanceReplicationCodec::kSharedAppearanceGuid);
        out.write_uint64(look->shared_appearance_guid);
        out.write_sip(CharacterCustomizationCodec::kHandle);
        out.write_bit_range(look->customization.data(), 0, look->customization_bits);
        // Retail ends the stream with the record that wears the look (SIP 9 and its guid), and the client builds that
        // record's body: a look cut out of another actor's stream must not carry that actor's here.
        out.write_sip(handle);
        out.write_uint64(record_guid);
        out.write_sip(0);
        return out;
    }
    if (!gear.empty()) AppearanceReplicationCodec::write_appearance_ids(out, gear);
    out.write_sip(handle);
    out.write_uint64(record_guid);
    if (definition_guid) {
        out.write_sip(kDefinitionGuid);
        out.write_uint64(definition_guid);
    }
    out.write_sip(0);           // end of the property stream
    return out;
}

}  // namespace aoc::protocol::emit
