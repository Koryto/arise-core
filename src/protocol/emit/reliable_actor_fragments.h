#pragma once
#include "protocol/emit/bunch_writer.h"
#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {
// Reliable data for an already-open actor channel. Each returned bunch must
// be sent in its own packet; concatenating them defeats the MTU bound.
class ReliableActorFragments {
public:
    // `exports_end`, when not zero, is where an export section at the head of
    // the payload ends: the bunch then carries bHasPackageMapExports, as a
    // creature's first loot does (captured_mobloot_death_exports_ram_pkt2605,
    // one 3576-bit bunch). A payload too long for one bunch is split at the
    // export section's end first, the exports alone in the partial initial
    // fragment with the flag -- the split every NPC open makes
    // (net/npc/npc_emitter.h, "fragment 0").
    static std::vector<BunchWriter> encode(const BunchWriter& payload,
                                           uint32_t channel, uint16_t first_sequence, size_t exports_end = 0) {
        constexpr size_t chunk_bits=kChunkBits;
        if (!payload.bit_pos() || payload.bit_pos()>kMaxPayloadBits || !channel || first_sequence>=1024 ||
            exports_end>payload.bit_pos() || exports_end>chunk_bits)
            throw std::invalid_argument("Invalid reliable actor payload");
        std::vector<BunchWriter> fragments;
        const bool partial=payload.bit_pos()>chunk_bits;
        std::vector<std::pair<size_t,size_t>> pieces;
        size_t from=0;
        if (partial && exports_end) { pieces.push_back({0,exports_end}); from=exports_end; }
        for(size_t offset=from;offset<payload.bit_pos();offset+=chunk_bits)
            pieces.push_back({offset,std::min(chunk_bits,payload.bit_pos()-offset)});
        for(const auto& [offset,count]:pieces) {
            BunchWriter out;
            out.write_bit(0);out.write_bit(0);out.write_bit(1); // control, paused, reliable.
            out.write_sip(channel);
            out.write_bit(exports_end && offset==0); // PME: the fragment the exports are in.
            out.write_bit(0);out.write_bit(partial); // mapped GUIDs, partial.
            out.write_bits((first_sequence+fragments.size())&1023,10);
            if(partial) {
                out.write_bit(offset==0);out.write_bit(0);
                out.write_bit(offset+count==payload.bit_pos());
            }
            // AoC reads ChName on every reliable fragment, including continuations.
            out.write_bit(1);out.write_sip(102);
            // BunchDataBits as the client reads it, SerializeInt(bits, 8224):
            // 14 bits for a bunch under 32 data bits, 13 above. A fixed 13
            // made the client take a short bunch's first payload bit as a
            // 14th length bit and drop the connection on the overflow; a
            // 28-bit `bInStealth` block, from a probe since removed, was the
            // first to go through here (docs/bunch-header-data-bits.md).
            out.write_serialize_int(static_cast<uint32_t>(count), ue5::kBunchDataBitsMax);
            out.write_bit_range(payload.data(),offset,count);
            fragments.push_back(std::move(out));
        }
        return fragments;
    }

    // The payload one fragment carries: 512 bytes, this server's own size, one fragment to a packet (the split:
    // docs/inventory-wire.md:62-67).
    static constexpr size_t kChunkBits = 512 * 8;
    // The most fragments encode() takes. 64 is this server's own cap; the client reassembles a reliable payload of up to
    // 65 536 bytes (net.MaxConstructedPartialBunchSizeBytes, checked at protocol notes, read in
    // docs/crafting.md C5c, :3845-3851), and 64 x 512 bytes = 32 768 stays under it.
    static constexpr size_t kMaxFragments = 64;
    // The most payload encode() takes: kMaxFragments of kChunkBits, 262 144 bits. A payload past it makes encode()
    // throw, so a caller that may build more than that measures what it hands encode() against this and splits it.
    // That is the payload alone: send_reliable_blocks passes its blocks on as they are, so the header bits each
    // fragment adds are not counted here, and nothing else is added before the cap is read.
    static constexpr size_t kMaxPayloadBits = kMaxFragments * kChunkBits;
};
}
