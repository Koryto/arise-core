#pragma once
// Retail's phase-out around a respawn, on the owner's own pawn channel (docs/moving-a-player.md "The phase-out", #1743).
//
// captures.zip `unstuck_death_dying/aoc_tank_dying_20260203_172417.pcap`, the tank's pawn channel 9, packets as
// src/protocol/tools/pcap_to_jsonl.py numbers them (pkt_idx; the docs' older numbering is about 50 higher, 2878/4546):
//
//   2827, after the client's 148 and before the reliable 76 that places the corpse, unreliable:
//     pawn actor block, 18 bits   [0 no checksum][SIP 3][1][SIP 0]            AActor.bHidden 1
//     PlayerInfo (1888676), 99 bits [0][SIP 19][1][SIP 20][0][SIP 59][double][SIP 0]
//                                    UCharacterInfo.bIsPhasedOut 1, bClientIsReadyToPhaseIn 0 (and the home respawn's
//                                    HomeAttunementLastUsed, which EmberspringService sends on its own)
//   4483 C>S, reliable, pawn 77 ServerClientIsReadyToPhaseIn, no parameter
//   4486, with the reliable 76 that lets the pawn fall (MOVE_Falling):
//     pawn actor block, 18 bits   [0][SIP 3][0][SIP 0]                        bHidden 0
//     PlayerInfo, 27 bits         [0][SIP 19][0][SIP 20][1][SIP 0]            bIsPhasedOut 0, bClientIsReadyToPhaseIn 1
//
// Handle 3 is AActor's bHidden (tools/decode_mount_opens.py PAWN, the pawn's own handles read to the last bit there).
// 19 and 20 are UCharacterInfo's bIsPhasedOut and bClientIsReadyToPhaseIn, the two bools after bGmNoClip
// (client type layout; CharacterName is 8 and Level 13 on the same
// layout, docs/gm-tag-replication.md). Why it matters to the client: its local resurrection keeps MOVE_None for a
// character whose CharacterInfo says bIsPhasedOut (protocol notes, client_routine.txt), so a
// respawned client stays put until it sends 77.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/world_attunements_codec.h"

#include <cstdint>

namespace aoc::players {

struct PhaseOutCodec {
    static constexpr uint32_t kBHiddenHandle = 3;
    static constexpr uint32_t kIsPhasedOutHandle = 19;
    static constexpr uint32_t kClientIsReadyToPhaseInHandle = 20;
    /// ABaseCharacter's ServerClientIsReadyToPhaseIn: pawn field 77, the one after ReliableClientMoveResponsePacked 76
    /// (protocol/emit/move_response_codec.h; tank 4483 reads 77 in 8 bits with no parameter).
    static constexpr uint32_t kServerClientIsReadyToPhaseInField = 77;

    /// The pawn's own property stream: bHidden.
    static protocol::emit::BunchWriter pawn_properties(bool hidden) {
        protocol::emit::BunchWriter out;
        out.write_bit(0);
        out.write_sip(kBHiddenHandle);
        out.write_bit(hidden);
        out.write_sip(0);
        return out;
    }

    /// PlayerInfo's stream: phased out (bIsPhasedOut 1, bClientIsReadyToPhaseIn 0) or back in (0, 1), as 2827 and 4486.
    static protocol::emit::BunchWriter player_info_properties(bool phased_out) {
        protocol::emit::BunchWriter handles;
        handles.write_sip(kIsPhasedOutHandle);
        handles.write_bit(phased_out);
        handles.write_sip(kClientIsReadyToPhaseInHandle);
        handles.write_bit(!phased_out);
        return protocol::emit::WorldAttunementsCodec::properties(handles);
    }

    /// Both blocks for the owner's pawn channel, the pawn's first as retail sends them. `player_info` is the stably
    /// named PlayerInfo's object id (player block base + 21).
    static protocol::emit::BunchWriter blocks(uint64_t player_info, bool phased_out) {
        auto out = protocol::emit::CharacterReplicationCodec::actor_block(pawn_properties(phased_out));
        const auto info = protocol::emit::WorldAttunementsCodec::player_info_block(player_info, player_info_properties(phased_out));
        out.write_bit_range(info.data(), 0, info.bit_pos());
        return out;
    }
};

}  // namespace aoc::players
