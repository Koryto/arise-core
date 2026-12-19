// Holds the body moved out of npc_interact_info_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/npc_interact_info_codec.h"

namespace aoc::protocol::emit {

BunchWriter NpcInteractInfoCodec::properties(const std::optional<FIntrepidNetworkGUID>& appearance,
                                             const NpcInteractInfo& info) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    if (info.exact_location_spawn) {
        out.write_sip(kExactLocationSpawn);
        out.write_bit(1);
    }
    if (appearance) {
        out.write_sip(kAppearanceComponent);
        write_intrepid_guid(out, *appearance);
    }
    if (info.emote_anim) {
        out.write_sip(kEmoteAnimation);
        out.write_uint64(info.emote_anim);
    }
    if (info.idle_anim) {
        out.write_sip(kIdleAnimation);
        out.write_bits(info.idle_anim, kIdleAnimationBits);
    }
    if (info.voice) {
        out.write_sip(kVoiceId);
        out.write_uint64(info.voice);
    }
    // A zero field is not sent (the header): a population creature at an
    // ExactLocation spawn sends h27 alone.
    if (info.pop_instance) {
        out.write_sip(kPopInstanceId);
        out.write_uint64(info.pop_instance);
    }
    if (info.pop_asset) {
        out.write_sip(kPopAssetId);
        out.write_uint64(info.pop_asset);
    }
    out.write_sip(0);  // end of the rep layout
    return out;
}

}  // namespace aoc::protocol::emit
