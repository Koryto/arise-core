#pragma once
// Whether a bunch with these flags carries ChName (bIsHardcoded + a packed
// EName index, or an FString name) right after its ChSeq/partial-subflags.
//
// `UNetConnection::ReceivedPacket` (protocol notes,
// `v66 = v65 & 9`) reads it on bReliable or bOpen alone -- there is no
// partial/partial-initial exception, so a reliable continuation carries
// ChName too. `try_parse_bunch` (game_server_inbound.inl) used to gate this
// read on `(b_reliable || b_open) && (!b_partial || b_partial_init)`, which
// skipped ChName on every reliable continuation and then misread the bunch's
// BunchDataBits from the name's own bits (409+512k instead of the real
// length). `packet_parser.cpp:88`'s `parse_bunch_header` -- the one S>C
// bunch-header reader -- already reads the field this way, and every S>C
// reader now calls it instead of a typed-out copy of this same boolean.
//
// Pulled out into its own dependency-free header so that `try_parse_bunch`
// (C>S, the one caller this gate is still for) and a test can call the one
// gate instead of a second typed-out copy of the same boolean, without
// either pulling in `connection_teardown.h`'s heavier
// `WorldState`/`CharacterEffectWorld`/`NpcAggro` dependencies for a one-line
// predicate.
#include <cstdint>

namespace aoc::net {

inline bool bunch_carries_ch_name(bool b_reliable, bool b_open) {
    return b_reliable || b_open;
}

} // namespace aoc::net
