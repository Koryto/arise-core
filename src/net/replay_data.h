#pragma once
// ============================================================================
//  replay_data.h — a captured session, on disk and in memory.
//
//  S>C packets recorded while the emulator stood between a client and a real
//  server. The file keeps raw packet bytes with the metadata needed to send
//  them again: where each bunch starts, how long it is, and what the outer
//  header said. Replaying rewrites those outer fields -- magic, session id,
//  client id, sequence, ack, custom field -- so a recorded packet fits the
//  session it is being replayed into.
//
//  It is still the backbone of the native server, not only of replay mode:
//  the bootstrap ships captured packets and splices its own bunches into
//  them, which is why `--replay reference trace --no-replay-loop` is what
//  every launch script passes.
//
//  Lifted out of game_server.h unchanged so the code that builds packets
//  from it can become a class of its own.
// ============================================================================

#include "protocol/wire/ue5_primitives.h"

#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

// ─── Packet Replay System ───────────────────────────────────────────────────
//
// Captures S>C packets from a real server relay session and replays them
// in a local-only emulation mode.  The replay file stores raw packet bytes
// with metadata; the engine rewrites outer headers (magic, session, client,
// seq/ack, custom field) to match the current session.

struct ReplayPacketInfo {
    uint32_t timestamp_ms;      // relative to first packet
    uint16_t original_seq;
    uint16_t original_ack;
    uint16_t bunch_start_bit;   // bit offset where bunch data starts
    uint16_t bunch_bits;        // number of bunch data bits
    uint8_t  has_pkt_info;
    uint8_t  has_srv_frame;
    uint8_t  frame_time;
    uint16_t jitter;
    uint8_t  hist_count;
    std::vector<uint8_t> raw;   // full original packet bytes
};

struct ReplayData {
    static constexpr uint32_t MAGIC = 0x52504C59; // 'RPLY'
    uint32_t packet_count = 0;
    uint8_t  server_custom_field[6] = {};
    uint8_t  client_custom_field[6] = {};
    uint8_t  session_id = 0;
    uint8_t  client_id = 0;
    uint16_t initial_seq = 0;
    uint16_t initial_ack = 0;
    std::vector<ReplayPacketInfo> packets;

    // (Removed 2026-04-23: allow_variable_name toggle.  The patcher it
    //  gated is gone.)

    bool load(const std::string& path);

    // ─── FString patcher REMOVED (2026-04-23) ──────────────────────────
    //
    // Everything that used to live in this region — NameSite,
    // kPawnNametagSite / kHudNameSite, kOriginalNameChars / kMaxNameChars,
    // legacy kName* / kPawnName* aliases, ReplayData's private bit
    // read/write primitives, walk_2bit_partial_find_bdb,
    // find_name_bunch_bdb_bit, apply_safe_10char_patch,
    // patch_fstring_variable, patch_character_name, patch_pawn_nametag —
    // was machinery for post-hoc mutation of captured bunch bytes.
    //
    // That approach is dead.  Captured-packet patching was structurally
    // fragile: modifying a property's bytes requires cross-packet
    // invariants (BDB, subsequent bunch references, mask coherence) that
    // we don't fully own.  Even when every bit-level step was provably
    // correct, the client still rejected the packet.
    //
    // Replaced by full RepLayout synthesis.  Server-side state
    // (name, class, location, etc.) flows directly into
    // src/protocol/emit/ at packet-build time.  See the Phase II plan.
    //
    // Git history (commit preceding 2026-04-23 cleanup) has the old code
    // if any of it ever needs to be resurrected.

    // ── Phase M5.6b — Archetype (class) ID patch ─────────────────────────
    //
    // Located by scanning the 400-packet bootstrap for the 8 known
    // archetype IDs (17747..17754 = Bard..Tank) as u16-LE at every bit
    // offset.  Only one hit: pkt idx 22 (PlayerController ActorOpen),
    // bits 5823 and 5967, both encoding 17748 = Cleric.  RandomChar is
    // a Cleric.
    //
    // Two copies because archetype is replicated on both PlayerState
    // and PlayerController (or appears in two RepLayout Cmds on the
    // same actor).  Patching both keeps the captured stream internally
    // consistent.
    //
    // u16 means AoC uses a uint16_t enum/ID for archetype — 8 values
    // comfortably fit.  We write the low 16 bits of profile.archetype_id;
    // higher bits are silently dropped (they're zero for valid IDs).
    static constexpr size_t kArchetypePacketIndex = 22;
    static constexpr size_t kArchetypeBits        = 16;
    static constexpr size_t kArchetypeBit1        = 5823;
    static constexpr size_t kArchetypeBit2        = 5967;

    bool patch_archetype_id(uint64_t archetype_id);
};
