// Holds the bodies moved out of character_info_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/character_info_codec.h"

namespace aoc::protocol::emit {

BunchWriter CharacterInfoCodec::identity(const Identity& who) {
        BunchWriter out;
        out.write_bit(0);  // no checksum
        for (uint32_t word = 0; word < 4; ++word) {
            out.write_sip(kCharacterGuid + word);
            out.write_uint32(who.guid[word]);
        }
        if (!who.name.empty()) {
            out.write_sip(kCharacterName);
            out.write_fstring_ansi(who.name);
        }
        if (!who.owner_name.empty()) {
            out.write_sip(kCreatureOwnerName);
            out.write_fstring_ansi(who.owner_name);
        }
        out.write_sip(kServerId);
        out.write_uint32(who.server_id);
        out.write_sip(0);
        return out;
}

BunchWriter CharacterInfoCodec::hide_nameplate(bool hide) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kHideNameplate);
        out.write_bit(hide);
        out.write_sip(0);
        return out;
}

BunchWriter CharacterInfoCodec::hide_nameplate_and_targeted(bool hide) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(kHideNameplate);
        out.write_bit(hide);
        out.write_sip(kHideNameplateWhenTargeted);
        out.write_bit(hide);
        out.write_sip(0);
        return out;
}

}  // namespace aoc::protocol::emit
