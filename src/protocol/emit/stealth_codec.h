#pragma once
// Whether a character is in stealth (docs/abilities.md, "Stealth").
//
// `ABaseCharacter::StealthInfo` is an `FStealthInfo` whose one reflected
// member is `bInStealth`, and it is `RepNotify`: `OnRep_Stealth` is what
// fades the model and what `IsStealthed()` answers from. A `Rogue_Stealth`
// buff on its own changes neither -- the client showed the icon, stayed
// visible, and kept every ability that asks for stealth locked.
//
// Retail sends it as an actor property block on the pawn's own channel, the
// same 18 bits in every capture of the rogue set:
//
//     08 03 00   after Stealth                        in stealth
//     08 01 00   after Thump, Thrash, Shadow Cascade,  out of it
//                Sleep Dart, Feint Devious, the rope
//
// which is [0][SIP 66][bInStealth][SIP 0]: the same leading bit every
// property block this server writes carries, then handle 66 and one bit.
// Read without the leading bit the same bytes say "handle 4 = 3 or 1", and
// the bits on the wire are identical either way; `test_stealth_codec`
// rebuilds both captured payloads from this.
#include "protocol/emit/bunch_writer.h"
#include <cstdint>

namespace aoc::protocol::emit {

class StealthCodec {
public:
    static constexpr uint32_t kInStealth = 66; // ABaseCharacter::StealthInfo.bInStealth

    // The property payload alone, as the capture shows it.
    static BunchWriter payload(bool in_stealth) {
        BunchWriter body;
        body.write_bit(0);
        body.write_sip(kInStealth);
        body.write_bit(in_stealth);
        body.write_sip(0);
        return body;
    }

    // The content block for the pawn's channel: [hasRepLayout=1][isActor=1]
    // [SIP payload bits][payload].
    static BunchWriter block(bool in_stealth) {
        const auto body = payload(in_stealth);
        BunchWriter out;
        out.write_bit(1);
        out.write_bit(1);
        out.write_sip(body.bit_pos());
        out.write_bit_range(body.data(), 0, body.bit_pos());
        return out;
    }
};
}
