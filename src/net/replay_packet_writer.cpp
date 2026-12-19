// Holds the bodies moved out of replay_packet_writer.h.
// The header's own file comment explains the thing.
#include "net/replay_packet_writer.h"

#include "net/connection/client_state.h"
#include "net/connection/sc_packet_prefix.h"
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/packet_reader.h"
#include "protocol/wire/ue5_primitives.h"

#include <spdlog/spdlog.h>

#include <cstring>
#include <unordered_map>

namespace aoc::net {

std::vector<ReplayPacketWriter::ChSeqPatch> ReplayPacketWriter::find_chseq_offsets(
    const uint8_t* data, size_t byte_len, size_t bunch_bits)
{
    namespace wire = aoc::protocol::wire;

    std::vector<ChSeqPatch> patches;
    wire::PacketReader r(data, byte_len, bunch_bits);

    while (r.pos() + 20 < bunch_bits) {
        size_t start = r.pos();
        auto bunch = wire::parse_bunch_header(r, bunch_bits);
        if (!bunch) break;

        // Same drift guard this scan has always used: a channel index
        // this large means the walk landed inside payload bits.
        if (bunch->channel > 32766u) break;

        if (bunch->is_reliable) {
            // Guard: if the ChSequence bit is in the last 5% of the
            // packet the parser has almost certainly drifted into a
            // payload (e.g. ch=12352@7474 in a 7665-bit packet = 97.5%).
            // A real bunch starting that late has <191 bits for its
            // entire header + data, making it vanishingly rare AND
            // impossible to carry meaningful actor/channel-open data.
            // Patching those bits would corrupt the real payload that
            // occupies them, causing NMT_UnknownChannelType on the
            // client. Threshold: offset*20 > bunch_bits*19 <=> pos > 95%.
            if (bunch->ch_sequence_bit_offset * 20 > bunch_bits * 19) {
                break; // too close to end → stop scanning this packet
            }
            patches.push_back({static_cast<uint16_t>(bunch->ch_sequence_bit_offset),
                               static_cast<uint16_t>(bunch->channel),
                               /*skip=*/false, /*retransmit=*/false,
                               /*soft_name=*/!bunch->channel_name_hardcoded});
        }

        size_t next_pos = bunch->data_start_bit + bunch->bunch_data_bits;
        if (next_pos > bunch_bits) break; // drifted
        r.set_pos(next_pos);

        if (r.pos() <= start) break; // safety
    }

    return patches;
}

ReplayPacketWriter::RenumberStats ReplayPacketWriter::renumber_chseq_for_bootstrap(
    std::vector<PktPatchInfo>& pkt_info, uint16_t current_base)
{
    RenumberStats stats;
    constexpr uint16_t MAX_JUMP = 512; // half the 10-bit window

    // ── Phase 1b ────────────────────────────────────────────────────
    std::unordered_map<uint16_t, uint16_t> expected_next; // ch → next raw chSeq expected
    std::unordered_map<uint16_t, uint16_t> last_raw;      // ch → last accepted raw chSeq
    std::unordered_map<uint16_t, bool> seed_hardcoded;    // ch → seed's ChName was hardcoded
    for (size_t i = 0; i < pkt_info.size(); ++i) {
        auto& pi = pkt_info[i];
        for (auto& patch : pi.patches) {
            uint16_t chseq = static_cast<uint16_t>(
                ue5::read_bits_at(pi.aligned.data(), pi.aligned.size(),
                                 patch.bit_offset, 10));
            auto eit = expected_next.find(patch.ch_index);
            if (eit == expected_next.end()) {
                // First occurrence → accept as seed unconditionally
                expected_next[patch.ch_index] = (chseq + 1) & 0x3FF;
                last_raw[patch.ch_index]      = chseq;
                seed_hardcoded[patch.ch_index] = !patch.soft_name;
                ++stats.accepted;
            } else {
                uint16_t gap = (chseq - eit->second) & 0x3FF;
                if (gap <= MAX_JUMP) {
                    eit->second              = (chseq + 1) & 0x3FF;
                    last_raw[patch.ch_index] = chseq;
                    ++stats.accepted;
                } else {
                    auto lr_it = last_raw.find(patch.ch_index);
                    bool seed_ok = seed_hardcoded[patch.ch_index];
                    if (seed_ok && lr_it != last_raw.end() && chseq == lr_it->second) {
                        patch.retransmit = true;
                        ++stats.retransmits_1b;
                        spdlog::info("[Bootstrap] RETRANSMIT ChSeq: pkt#{} ch={} "
                                     "chseq={} (matches last_raw) bit_off={}",
                                     i + 1, patch.ch_index, chseq, patch.bit_offset);
                    } else {
                        patch.skip = true;
                        ++stats.rejected;
                        if (stats.rejected <= 20)
                            spdlog::error("[Bootstrap] FALSE-POS ChSeq: pkt#{} ch={} "
                                          "got={} gap={} expected={} bit_off={} → SKIP",
                                          i + 1, patch.ch_index, chseq, gap,
                                          eit->second, patch.bit_offset);
                    }
                }
            }
        }
    }
    spdlog::warn("[Bootstrap]  ChSeq filter: {} accepted, {} retransmits, {} rejected (false-pos)",
                 stats.accepted, stats.retransmits_1b, stats.rejected);

    // ── Phase 2 ─────────────────────────────────────────────────────
    std::unordered_map<uint16_t, uint16_t> ch_next;       // ch → next chSeq to assign
    std::unordered_map<uint16_t, uint16_t> last_assigned; // ch → last chSeq assigned
    for (auto& pi : pkt_info) {
        if (pi.patches.empty()) continue;
        for (const auto& patch : pi.patches) {
            if (patch.skip) { ++stats.skipped; continue; }

            auto it = ch_next.find(patch.ch_index);
            if (it == ch_next.end()) {
                ch_next[patch.ch_index] = (current_base + 1) & 0x3FF;
                it = ch_next.find(patch.ch_index);
            }

            uint16_t new_chseq;
            if (patch.retransmit) {
                auto la_it = last_assigned.find(patch.ch_index);
                if (la_it != last_assigned.end()) {
                    new_chseq = la_it->second;
                    ++stats.retransmits_2;
                } else {
                    // Retransmit before original (shouldn't happen) — treat as new
                    new_chseq = it->second;
                    it->second = (new_chseq + 1) & 0x3FF;
                    last_assigned[patch.ch_index] = new_chseq;
                    ++stats.renumbered;
                }
            } else {
                new_chseq = it->second;
                it->second = (new_chseq + 1) & 0x3FF;
                last_assigned[patch.ch_index] = new_chseq;
                ++stats.renumbered;
            }

            // 10 bits (client_routine.txt:1441) — a 12-bit patch here used
            // to also overwrite the two header bits that follow this
            // field (bunch-header spec, game_server_bootstrap.inl).
            ue5::patch_bits(pi.aligned.data(), pi.aligned.size(),
                           patch.bit_offset, new_chseq, 10);
        }
    }
    spdlog::info("[Bootstrap]  Renumbered {} ChSequence values ({} retransmits patched, {} skipped/false-pos)",
                 stats.renumbered, stats.retransmits_2, stats.skipped);
    return stats;
}

size_t ReplayPacketWriter::build_bootstrap_packet(uint8_t* buf, size_t buf_cap,
                                                  const ::bootstrap::BootstrapPacket& bpkt,
                                                  ClientState& cs,
                                                  const uint8_t* patched_data)
{
    if (!bpkt.bunch_data || bpkt.bunch_bits == 0 || buf_cap < 2048) return 0;

    std::memset(buf, 0, buf_cap);
    size_t off = 0;

    // ── Packet prefix (outer + notify + history + custom field) ───
    write_sc_packet_prefix(buf, buf_cap, off, cs,
                           /*handshake=*/false,
                           bpkt.hist_count);

    // ── PacketInfo ─────────────────────────────────────────────────
    // has_sft goes out whether or not there is PacketInfo, as in
    // build_replay_packet and for the same reason: the table in
    // src/data/bootstrap_data.h was generated (gen_bootstrap_data.py,
    // 2026-02-21) with the frame-time bit read on every packet, before
    // the fix that reads it only inside PacketInfo. Its 125 packets with
    // has_sft=1 are all among the 412 of 500 without PacketInfo, where
    // has_sft and frame_time are the first bits of the first bunch and
    // bunch_data starts after them. The table and this writer move
    // together; build_replay_packet says why.
    ue5::write_bits(buf, buf_cap, off, bpkt.has_pkt_info, 1);
    if (bpkt.has_pkt_info) {
        ue5::write_bits(buf, buf_cap, off, bpkt.jitter, 10);
    }
    ue5::write_bits(buf, buf_cap, off, bpkt.has_sft, 1);
    if (bpkt.has_sft) {
        ue5::write_bits(buf, buf_cap, off, bpkt.frame_time, 8);
    }

    // ── Bunch data ──────────────────────────────────────────────────
    // If patched_data is given, it's already aligned (bit_shift=0) with
    // corrected ChSequence values.  Otherwise use the raw embedded data.
    size_t src_bit, remaining, src_len;
    const uint8_t* src;
    if (patched_data) {
        src = patched_data;
        src_bit = 0;
        remaining = bpkt.bunch_bits;
        src_len = (bpkt.bunch_bits + 7) / 8;
    } else {
        src = bpkt.bunch_data;
        src_bit = bpkt.bit_shift;
        remaining = bpkt.bunch_bits;
        src_len = bpkt.bunch_bytes;
    }

    // Fast path: copy 8-bit chunks
    while (remaining >= 8 && (src_bit + 8) / 8 <= src_len) {
        // Read 8 bits from src at src_bit offset (LSB-first)
        uint8_t byte_val = 0;
        size_t sb = src_bit / 8;
        int    si = src_bit % 8;
        if (si == 0 && sb < src_len) {
            byte_val = src[sb];
        } else if (sb + 1 < src_len) {
            byte_val = static_cast<uint8_t>((src[sb] >> si) | (src[sb + 1] << (8 - si)));
        } else if (sb < src_len) {
            byte_val = static_cast<uint8_t>(src[sb] >> si);
        }
        ue5::write_bits(buf, buf_cap, off, byte_val, 8);
        src_bit += 8;
        remaining -= 8;
    }
    // Copy remaining bits
    for (size_t i = 0; i < remaining; ++i) {
        size_t sb = (src_bit + i) / 8;
        int    si = (src_bit + i) % 8;
        uint8_t bit = (sb < src_len) ? ((src[sb] >> si) & 1) : 0;
        ue5::write_bits(buf, buf_cap, off, bit, 1);
    }

    // ── Termination ────────────────────────────────────────────────
    // NO sentinel bit here — the captured bunch data already includes
    // all bunches; adding a sentinel=1 causes UE5 to try parsing a
    // phantom bunch from the termination padding → error → close.
    return ue5::add_termination(buf, buf_cap, off);
}

void ReplayPacketWriter::patch_replay_chseq(uint8_t* buf, size_t buf_cap,
                                            size_t bunch_start_bit, size_t bunch_bits,
                                            ClientState& cs)
{
    if (bunch_bits == 0) return;

    // Extract bunch bits into a byte-aligned temp buffer for find_chseq_offsets.
    const size_t bunch_bytes = (bunch_bits + 7) / 8;
    std::vector<uint8_t> tmp(bunch_bytes, 0);
    for (size_t i = 0; i < bunch_bits; ++i) {
        size_t src = bunch_start_bit + i;
        uint64_t bit = ue5::read_bits(buf, buf_cap, src, 1);
        if (bit) tmp[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
    }

    // Locate chSeq positions (relative to tmp / bunch start).
    auto patches = find_chseq_offsets(tmp.data(), tmp.size(), bunch_bits);

    // Apply each patch: assign consecutive chseq from our tracker.
    int num_patched = 0;
    for (const auto& p : patches) {
        if (p.skip) continue;

        uint32_t ch = p.ch_index;
        auto& tracker = cs.last_outgoing_reliable_chseq[ch];

        uint16_t new_chseq;
        if (tracker == 0) {
            // First reliable bunch we've ever sent on this channel.
            // Start from in_reliable_base + 1 (matches PcEmitter open
            // pattern: ch=3 opens at base+1, then ch=3 increments by 1
            // per subsequent reliable bunch).
            new_chseq = static_cast<uint16_t>((cs.in_reliable_base + 1) & 0x3FF);
            if (new_chseq == 0) new_chseq = 1;  // never assign 0 (uninit sentinel)
        } else {
            new_chseq = static_cast<uint16_t>((tracker + 1) & 0x3FF);
            if (new_chseq == 0) new_chseq = 1;
        }
        tracker = new_chseq;

        // Patch in our buffer at absolute bit offset.  ChSeq is 10 bits
        // (PM20 confirmed via RE of client_routine).
        size_t abs_off = bunch_start_bit + p.bit_offset;
        ue5::patch_bits(buf, buf_cap, abs_off, new_chseq, 10);
        ++num_patched;
    }

    if (num_patched > 0) {
        spdlog::debug("[chSeq-renumber] patched {} of {} chseqs",
                      num_patched, patches.size());
    }
}

size_t ReplayPacketWriter::build_replay_packet(uint8_t* buf, size_t buf_cap,
                                               const ReplayPacketInfo& rpkt,
                                               ClientState& cs)
{
    // Skip empty packets and captured keepalives (no bunch data)
    if (rpkt.raw.empty() || buf_cap < rpkt.raw.size() + 32) return 0;
    if (rpkt.bunch_bits == 0) return 0;  // keepalive — caller sends its own

    // Zero the buffer — write_bits ORs into it
    std::memset(buf, 0, buf_cap);
    size_t off = 0;

    // ── Packet prefix (outer + notify + history + custom field) ───
    write_sc_packet_prefix(buf, buf_cap, off, cs,
                           /*handshake=*/false,
                           rpkt.hist_count);

    // ── PacketInfo (use original packet's values) ───────────────────
    // The frame-time bit is written whether or not there is PacketInfo.
    // UE5 has it only inside PacketInfo, and game_server_receive.inl and
    // the capture parsers read it that way now, but the metadata copied
    // here predates that fix: fixtures/reference trace was recorded with
    // the bit read on every packet. So on a packet without PacketInfo,
    // has_srv_frame is the first bunch bit, frame_time (after a 1) the
    // next eight, and bunch_start_bit lies one bit past the real start,
    // nine after a 1 -- and writing them back sends the captured bits
    // unchanged. 1,647 of the 29,010 packets have no PacketInfo, and all
    // 365 with has_srv_frame=1 are among them.
    //
    // This writer and whatever extracts that metadata have to move
    // together. Metadata taken again by UE5's rule (has_srv_frame 0,
    // bunch_start_bit one or nine bits earlier) would get a stray 0 bit
    // in front of its first bunch from this code; this code moved to
    // UE5's rule alone would drop the first one or nine bits of today's.
    // Either way the client reads every bunch of those packets from the
    // wrong bit. (extract_pkt_fixture.py and extract_bootstrap.py only
    // copy the stored values; the recorder that took them is not in the
    // tree.)
    ue5::write_bits(buf, buf_cap, off, rpkt.has_pkt_info, 1);
    if (rpkt.has_pkt_info) {
        ue5::write_bits(buf, buf_cap, off, rpkt.jitter, 10);
    }
    ue5::write_bits(buf, buf_cap, off, rpkt.has_srv_frame, 1);
    if (rpkt.has_srv_frame) {
        ue5::write_bits(buf, buf_cap, off, rpkt.frame_time, 8);
    }

    // ── Bunch data (originally verbatim; PM36 Phase 1 — patched) ───
    size_t our_bunch_start = off;  // remember bit offset for patcher
    if (rpkt.bunch_bits > 0 && rpkt.bunch_start_bit > 0) {
        const uint8_t* orig = rpkt.raw.data();
        size_t orig_len = rpkt.raw.size();
        size_t src = rpkt.bunch_start_bit;
        size_t remaining = rpkt.bunch_bits;

        // Copy in 8-bit chunks for speed
        while (remaining >= 8) {
            uint8_t byte = static_cast<uint8_t>(
                ue5::read_bits(orig, orig_len, src, 8));
            ue5::write_bits(buf, buf_cap, off, byte, 8);
            remaining -= 8;
        }
        // Copy remaining bits
        for (size_t i = 0; i < remaining; ++i) {
            uint64_t bit = ue5::read_bits(orig, orig_len, src, 1);
            ue5::write_bits(buf, buf_cap, off, static_cast<uint32_t>(bit), 1);
        }
    }

    // ── PM36 (2026-04-29) — Path C Phase 1: chSeq RENUMBER ─────────
    //
    // Captured bunches reference chSeq values from THEIR session's
    // per-channel counters.  In NATIVE mode (PcEmitter opens ch=3 at
    // chSeq=954, then captured world data references chSeq=955+
    // assuming captured pkts 22-46 ran), the renumber makes captured
    // bunches contiguous with our native emits → flushes client queue.
    //
    // ── PM41 (2026-04-30) — GATE TO NATIVE MODE ONLY ───────────────
    //
    // The legacy replay path (launch_all.bat, no --native flag) ALIGNS
    // our session's out_seq to the captured initSeq via
    //   "[Replay] Overriding initial_seq=14265 (in_reliable_base=1977)"
    // This makes captured chSeq values flow naturally without renumber.
    //
    // PM36's unconditional renumber BROKE legacy replay because it
    // overwrote those captured-aligned chSeq values with new sequential
    // ones starting from (in_reliable_base+1) & 0x3FF = 954.  Captured
    // expected 1978; client received 954 → 1024-bunch gap → buffered
    // forever or dropped → world never populates.
    //
    // Gate: only renumber when --no-replay-loop is set (native mode).
    // In legacy mode (disable_replay_loop=false), preserve captured
    // chSeq values so the replay's initSeq alignment works as designed.
    //
    // Side effects (native mode only):
    //   - REPLAY-DIAG bit-mismatch is EXPECTED here (we intentionally
    //     differ from captured).  REPLAY-DIAG below will warn but
    //     it's no longer fatal information.
    //   - cs.last_outgoing_reliable_chseq advances for each ch touched.
    if (rpkt.bunch_bits > 0 && replay_loop_disabled_) {
        patch_replay_chseq(buf, buf_cap, our_bunch_start,
                           rpkt.bunch_bits, cs);
    }

    // ── PM18 (2026-04-28) — bit-level diff diagnostic ──
    //
    // To prove or refute the cursor-desync hypothesis, compare our
    // re-emit's bunch bits against the captured packet's bunch bits
    // at the SAME relative offset.  If they differ at bit-i, our
    // prefix has shifted the bunch by some amount → cursor desync
    // on the client side → CNSF.
    //
    // Compares the FIRST min(bunch_bits, 64) bits and logs first diff.
    if (rpkt.bunch_bits > 0 && rpkt.bunch_start_bit > 0) {
        const size_t our_bunch_start = off - rpkt.bunch_bits;
        const size_t cap_bunch_start = rpkt.bunch_start_bit;
        // First sanity: prefix bit count must match captured.
        if (our_bunch_start != cap_bunch_start) {
            spdlog::warn("[REPLAY-DIAG] PREFIX BIT COUNT MISMATCH: "
                         "our_prefix={} cap_prefix={} delta={} "
                         "(hist={} pktInfo={} srvFrame={}) — bunch alignment shifted!",
                         our_bunch_start, cap_bunch_start,
                         static_cast<int64_t>(our_bunch_start) -
                             static_cast<int64_t>(cap_bunch_start),
                         rpkt.hist_count,
                         static_cast<int>(rpkt.has_pkt_info),
                         static_cast<int>(rpkt.has_srv_frame));
        }
        // PM18b: check ALL bunch bits, not just first 64.
        const size_t cmp_bits = rpkt.bunch_bits;
        bool aligned_match = true;
        size_t first_diff_bit = 0;
        for (size_t i = 0; i < cmp_bits; ++i) {
            size_t pos1 = our_bunch_start + i;
            size_t pos2 = cap_bunch_start + i;
            uint64_t b1 = ue5::read_bits(buf, buf_cap, pos1, 1);
            uint64_t b2 = ue5::read_bits(rpkt.raw.data(), rpkt.raw.size(), pos2, 1);
            if (b1 != b2) {
                aligned_match = false;
                first_diff_bit = i;
                break;
            }
        }
        if (!aligned_match) {
            // PM36 — bit mismatches are now EXPECTED for reliable bunches
            // because patch_replay_chseq overwrote captured chSeq values.
            // We log at debug level (not warn) so the signal isn't lost
            // but the noise doesn't drown the log.
            spdlog::debug("[REPLAY-DIAG] re-emit BUNCH BIT MISMATCH at bit+{} of {}: "
                          "our_bunch_start={} cap_bunch_start={} "
                          "hist={} pktInfo={} srvFrame={} "
                          "(expected: chSeq renumber active)",
                          first_diff_bit, rpkt.bunch_bits, our_bunch_start,
                          cap_bunch_start, rpkt.hist_count,
                          static_cast<int>(rpkt.has_pkt_info),
                          static_cast<int>(rpkt.has_srv_frame));
        }
    }

    // ── Termination ────────────────────────────────────────────────
    // NO sentinel bit — captured bunch data already ends at eff_bits.
    // Adding a 1-bit sentinel here becomes valid data in UE5's eff_bits
    // window: the receiver reads all bunches, then hits the extra 1,
    // interprets it as bControl=1, tries to parse a phantom bunch header,
    // and overflows → BunchHeaderOverflow → FaultDisconnect.
    // (Same fix already applied in build_bootstrap_packet.)
    size_t pkt_len = ue5::add_termination(buf, buf_cap, off);

    // PHASE 2c: verbose bunch logging (no-op unless config enables it).
    log_replay_packet_bunches(rpkt, cs.out_seq);

    return pkt_len;
}

}  // namespace aoc::net
