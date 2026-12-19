#pragma once
// ============================================================================
//  replay_packet_writer.h — a captured packet, made to fit this session.
//
//  A recorded S>C packet cannot simply be re-sent: its outer header names a
//  session, a client and a sequence that belonged to the session it was
//  captured in, and its reliable bunches carry channel sequence numbers the
//  client on the other end is not expecting. This is what rewrites them.
//
//  Five things live here, and they are the same job at different sizes:
//
//    build            a whole captured packet, rewritten for this client
//    build_bootstrap  one bootstrap packet, whose bunch we supply ourselves
//    patch_chseq      the reliable channel sequences inside a bunch
//    find_chseq_offsets   where those sequences sit, found by walking the
//                     bunch headers -- static, because it reads and decides
//                     nothing about a connection
//    renumber_chseq_for_bootstrap   the embedded bootstrap packets' ChSeq
//                     values, made contiguous per channel -- static for the
//                     same reason, and shared with its test
//
//  It holds no state of its own. The captured data belongs to the server
//  (forty places touch it) and every call is handed what it needs, which is
//  the only reason this could be lifted out at all: measured against the
//  rest of game_server.h it reached for two members and called nothing.
//
//  The remaining diagnostic hook, log_replay_packet_bunches, is empty and
//  kept: it is where a session that needs to see what went out puts its
//  logging, and an empty call in a hot path costs nothing. Its sibling
//  cnsf_forensic_scan (and the GameServer method of the same name it
//  called into, PM30) had no caller left to keep it in step for and is
//  gone, not converted, per the repo's rule to delete code nothing calls.
// ============================================================================

#include "net/replay_data.h"
#include "data/bootstrap_data.h"

#include <cstdint>
#include <vector>

// Only a reference is named below (build_bootstrap_packet, patch_replay_chseq,
// build_replay_packet): the full definition is the .cpp's business, which is
// where every member of ClientState this class touches is actually read or
// written.
struct ClientState;

namespace aoc::net {

class ReplayPacketWriter {
public:
    /// Where one reliable channel sequence sits inside an aligned bunch, and
    /// what the coherence check thought of it.
    struct ChSeqPatch {
        uint16_t bit_offset;         // of the ChSequence, within the aligned bunch
        uint16_t ch_index;           // UE5 channel index
        bool     skip       = false; // the check called it a false positive
        bool     retransmit = false; // same raw chSeq as the last accepted one
        bool     soft_name  = false; // ChName decoded as an FString (bHardcoded=0)
                                      // rather than a hardcoded name index -- the
                                      // marker `renumber_chseq_for_bootstrap` uses
                                      // to tell a real bunch header's first
                                      // occurrence on a channel from one the
                                      // parser landed on by coincidence
                                      // (docs/open-defects.md)
    };

    /// `replay_loop_disabled` is the one thing it reads from the server's
    /// configuration: with the loop off, a rewritten packet keeps the
    /// captured pacing fields instead of the live ones.
    explicit ReplayPacketWriter(bool replay_loop_disabled)
        : replay_loop_disabled_(replay_loop_disabled) {}

    /// Parse aligned bunch data to find all ChSequence bit positions for
    /// reliable bunches, through the one bunch-header reader,
    /// `aoc::protocol::wire::parse_bunch_header` (protocol/wire/packet_parser.h).
    ///
    /// Used to walk the header itself, with two bugs `parse_bunch_header`
    /// doesn't have: CloseReason read as SerializeInt(7) instead of the
    /// client's SerializeInt(15) (protocol notes), and
    /// a soft (FString) ChName's trailing 32-bit FName number never skipped
    /// (client_routine always appends one). Either misaligns every bunch
    /// after it in the same packet. On the embedded 500-packet bootstrap
    /// table this changed the offset list on 28 of 500 packets -- several
    /// of them false positives the old bugs produced by drifting into
    /// payload bits (e.g. a "channel" of 14978, 10146 or 7838, or channel
    /// 117 landing at bit 14 on three different packets), which the fixed
    /// reader no longer finds because it no longer drifts there.
    static std::vector<ChSeqPatch> find_chseq_offsets(
        const uint8_t* data, size_t byte_len, size_t bunch_bits);

    /// One packet's aligned bunch bytes plus the ChSequence positions
    /// `find_chseq_offsets` found in it -- what `renumber_chseq_for_bootstrap`
    /// walks and mutates, and what `bootstrap_loop`
    /// (game_server_bootstrap.inl) hands it.
    struct PktPatchInfo {
        std::vector<uint8_t> aligned;
        std::vector<ChSeqPatch> patches;
    };

    /// Counts from a `renumber_chseq_for_bootstrap` pass, for the caller's log.
    struct RenumberStats {
        int accepted     = 0; // Phase 1b: accepted as forward/exact
        int retransmits_1b = 0; // Phase 1b: tagged retransmit
        int rejected     = 0; // Phase 1b: tagged false-positive (skip)
        int renumbered   = 0; // Phase 2: assigned a fresh sequential value
        int retransmits_2 = 0; // Phase 2: re-used the original send's value
        int skipped      = 0; // Phase 2: skipped (false-positive from 1b)
    };

    /// The embedded bootstrap packets' ChSequence values, made contiguous
    /// per channel for this session -- the same renumbering `bootstrap_loop`
    /// used to do inline, moved here so it and its test
    /// (test_bootstrap_chseq_width.cpp) run the same code.
    ///
    /// Phase 1b -- retransmit-aware coherence filter: the capture is
    /// non-contiguous (intermediate packets from the original session are
    /// absent), so a channel's raw ChSeq normally jumps forward. A channel's
    /// first occurrence seeds `expected_next` unconditionally. A later value
    /// within MAX_JUMP forward of that is accepted and advances it. A
    /// backward value is either a retransmit (an ARQ resend carries the same
    /// raw ChSeq as the original -- some channels in the capture, e.g.
    /// ch=125, were retransmitted several times) or a false positive
    /// (`find_chseq_offsets` landed on a position that only looks like a
    /// ChSeq field; `patch.skip = true`, left untouched).
    ///
    /// A backward value is tagged retransmit only when it equals the last
    /// accepted raw value for its channel AND that channel's seed had a
    /// hardcoded ChName (`!patch.soft_name`). A seed with a soft (FString)
    /// name is itself usually a false positive -- `find_chseq_offsets`
    /// commits a soft name whenever its SaveNum decodes as in-range, which a
    /// SaveNum of 0 (an empty string) always does -- and a later position
    /// that happens to read the same raw value as that seed is another false
    /// positive, not a genuine retransmit of it. On the embedded data at
    /// base=300 this is channel 1: the seed at packet 99 (offset 3979) reads
    /// 0 with a soft ChName, and packet 129 (offset 2927, also reading 0)
    /// matched it and was misread as a retransmit before this check
    /// (docs/open-defects.md; test_bootstrap_chseq_width.cpp still pins this
    /// exact pair -- fixing find_chseq_offsets' own CloseReason and
    /// FName-number bugs changed its offset list on 28 of the embedded
    /// table's 500 packets, but not these two).
    ///
    /// Phase 2 -- sequential renumbering: walks the packets again in the
    /// same order, assigning each accepted position the next value of its
    /// channel's counter, starting at (current_base+1) & 0x3FF -- ChSeq is
    /// 10 bits (client_routine.txt:1441). A retransmit gets the value already
    /// assigned to the original send, so the client's duplicate detection
    /// discards it. Patches each field in place with `ue5::patch_bits(...,
    /// 10)`.
    ///
    /// Neither phase validates a channel's seed itself -- a false seed (like
    /// channel 88's used to be at packet 173, also a soft-named zero, until
    /// find_chseq_offsets' own fix above stopped it drifting there) still
    /// gets patched with a value the client never asks for, and the
    /// channel's real open bunch later in the capture is still renumbered
    /// and sent normally, just starting one value later than the client
    /// expects on that channel (docs/open-defects.md).
    static RenumberStats renumber_chseq_for_bootstrap(
        std::vector<PktPatchInfo>& pkt_info, uint16_t current_base);

    /// Build a packet from embedded bootstrap data.
    /// If patched_data is non-null, uses that aligned buffer instead of
    /// the raw bunch_data (for ChSequence-patched data with bit_shift=0).
    /// Writes: outer header + packed header + history + custom field +
    ///         PacketInfo + bunch data + sentinel + termination.
    /// Returns packet byte length, or 0 on failure.
    size_t build_bootstrap_packet(uint8_t* buf, size_t buf_cap,
                                  const ::bootstrap::BootstrapPacket& bpkt,
                                  ClientState& cs,
                                  const uint8_t* patched_data = nullptr);

    void log_replay_packet_bunches(const ReplayPacketInfo&, uint16_t) {}

    /// PM36 (2026-04-29) — Path C Phase 1: renumber captured chSeq values
    /// to be consecutive with our session's per-channel tracker.
    ///
    /// Inputs:
    ///   buf, buf_cap       — packet buffer being built
    ///   bunch_start_bit    — absolute bit offset where bunches begin
    ///   bunch_bits         — bunch data length
    ///   cs                 — ClientState (carries last_outgoing_reliable_chseq)
    ///
    /// Walks all reliable bunches via find_chseq_offsets(), patches each
    /// chSeq with cs.last_outgoing_reliable_chseq[ch] + 1.  Updates the
    /// tracker so subsequent bunches on the same ch are contiguous.
    void patch_replay_chseq(uint8_t* buf, size_t buf_cap,
                            size_t bunch_start_bit, size_t bunch_bits,
                            ClientState& cs);

    /// Build a replay packet from scratch: outer header, packed header,
    /// history, PacketInfo, custom field (from CURRENT session), and
    /// bunch data (verbatim from original capture).  This ensures the
    /// custom field matches the new session's value, not the original's.
    size_t build_replay_packet(uint8_t* buf, size_t buf_cap,
                               const ReplayPacketInfo& rpkt,
                               ClientState& cs);

private:
    bool replay_loop_disabled_ = false;
};

}  // namespace aoc::net
