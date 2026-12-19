#pragma once
// ============================================================================
//  sc_packet_prefix.h — the bits every server-to-client packet opens with.
//
//  Magic header, session and client id, the handshake bit, then UE5's packet
//  notification -- the packed header carrying our sequence and our
//  acknowledgement of theirs, plus the history words that tell the client
//  which of its packets we have seen.
//
//  Deliberately stops before the PacketInfo suffix: a synthesized packet
//  writes fixed values there and a replayed one copies the captured ones, so
//  each caller writes its own.
//
//  Its own header because both the handshake and the packet writer open
//  every packet with it, and neither has any business including the other.
// ============================================================================

#include "net/connection/client_state.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>

// ─── S>C packet-prefix writer ───────────────────────────────────────────────
//
// Writes the bits that every server→client packet starts with:
//   - Outer layer (38 bits): magic_header(32) + session_id(2) + client_id(3) + handshake_bit(1)
//   - FNetPacketNotify packed header (32 bits) + history word(s) (32 × hist_word_count bits)
//   - Optional AoC custom field (48 bits) if cs.custom_field_captured
//
// Does NOT write the PacketInfo suffix — that differs between synthesized
// packets (fixed bHasPktInfo=1, jitter=1023, bHasFrameTime=0) and replay-
// pass-through (values copied from the captured packet).  Each caller writes
// its own PacketInfo after calling this.
void write_sc_packet_prefix(uint8_t* buf, size_t cap, size_t& off,
                            const ClientState& cs,
                            bool handshake_bit,
                            uint16_t hist_word_count = 1);

