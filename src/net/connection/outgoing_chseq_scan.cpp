// Holds the bodies moved out of outgoing_chseq_scan.h.
// The header's own file comment explains the thing.
#include "net/connection/outgoing_chseq_scan.h"

namespace aoc::net {

std::vector<OutgoingBunch> parse_outgoing_bunches(
        const uint8_t* buf, size_t pkt_len, size_t eff_bits, size_t payload_start_bit) {
    std::vector<OutgoingBunch> out;
    size_t off = payload_start_bit;
    int bunch_idx = 0;
    // 20 bits is the shortest a legal header can be (bControl=0, bReliable=0,
    // one-byte ChIndex, bPartial=0, no ChName, BunchDataBits=0) -- the same
    // floor the scanner this replaced always required before starting a bunch.
    while (off + 20 <= eff_bits && bunch_idx < 32) {
        ++bunch_idx;
        const size_t bunch_start = off;
        OutgoingBunch b;
        b.header_start_bit = bunch_start;

        const bool b_ctrl = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
        if (b_ctrl) {
            if (off + 2 > eff_bits) break;
            b.open  = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
            b.close = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
            if (b.close) {
                // SerializeInt(max 15) is 3 or 4 bits depending on value;
                // 4 is the most it can take.
                if (off + 4 > eff_bits) break;
                (void)::ue5::read_serialize_int(buf, pkt_len, off, 15);  // CloseReason
            }
        }

        if (off + 2 > eff_bits) break;
        ::ue5::read_bits(buf, pkt_len, off, 1);  // bIsReplicationPaused
        b.reliable = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;

        if (off + 8 > eff_bits) break;  // SerializeIntPacked is at least one byte
        b.channel = static_cast<uint32_t>(::ue5::read_sip(buf, pkt_len, off));
        if (off > eff_bits || b.channel > kMaxValidOutgoingChannel) break;

        if (off + 3 > eff_bits) break;
        ::ue5::read_bits(buf, pkt_len, off, 1);  // bHasPackageMapExports
        ::ue5::read_bits(buf, pkt_len, off, 1);  // bHasMustBeMappedGUIDs
        b.partial = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;

        if (b.reliable) {
            // ChSequence: SerializeInt(1024) is always exactly 10 bits since
            // 1024 is a power of two (see ue5_primitives.h's serialize_int
            // width note); read raw, same as every writer above writes it.
            if (off + 10 > eff_bits) break;
            b.ch_seq = static_cast<uint16_t>(::ue5::read_bits(buf, pkt_len, off, 10));
        }

        // ── fix: the three partial sub-flags, previously never read ──
        // Every writer above emits them right after ChSequence whenever
        // bPartial is set; skipping them read bPartialInitial as the first
        // bit of ChName.
        if (b.partial) {
            if (off + 3 > eff_bits) break;
            ::ue5::read_bits(buf, pkt_len, off, 1);  // bPartialInitial
            ::ue5::read_bits(buf, pkt_len, off, 1);  // bPartialCustomExportsFinal
            ::ue5::read_bits(buf, pkt_len, off, 1);  // bPartialFinal
        }

        // ── fix: ChName, previously never read at all ──
        // Present whenever bReliable || bOpen, per every writer above and
        // phase1_parser.py's static_parse_name / parse_bunch_header.
        if (b.reliable || b.open) {
            if (off + 1 > eff_bits) break;
            const bool hardcoded = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
            if (hardcoded) {
                if (off + 8 > eff_bits) break;
                (void)::ue5::read_sip(buf, pkt_len, off);  // ChName EName index
            } else {
                // FString branch: our own writers only take this for an
                // empty name (NpcEmitter::write_close_header), but a
                // captured/spliced bunch may carry a real one -- int32
                // SaveNum (negative = UTF-16 code units), then that many
                // bytes, then the FName::Number.
                if (off + 32 > eff_bits) break;
                const int32_t save_num =
                    static_cast<int32_t>(::ue5::read_bits(buf, pkt_len, off, 32));
                if (save_num > 4096 || save_num < -4096) break;  // implausible
                if (save_num > 0) {
                    const size_t bytes = static_cast<size_t>(save_num);
                    if (off + bytes * 8 > eff_bits) break;
                    off += bytes * 8;
                } else if (save_num < 0) {
                    const size_t units = static_cast<size_t>(-save_num);
                    if (off + units * 16 > eff_bits) break;
                    off += units * 16;
                }
                if (off + 32 > eff_bits) break;
                ::ue5::read_bits(buf, pkt_len, off, 32);  // FName::Number
            }
        }

        if (off + 13 > eff_bits) break;
        b.bunch_data_bits = ::ue5::read_bunch_data_bits(buf, pkt_len, off);
        if (off + b.bunch_data_bits > eff_bits) break;  // payload would run past the packet
        off += b.bunch_data_bits;

        if (off == bunch_start) break;  // no progress -- refuse to spin
        out.push_back(b);
    }
    return out;
}

std::vector<OutgoingBunch> scan_outgoing_packet(const uint8_t* buf, size_t pkt_len) {
    std::vector<OutgoingBunch> empty;
    if (pkt_len < 8) return empty;
    const size_t eff_bits = ::ue5::strip_termination(buf, pkt_len);
    size_t off = 38;  // magic_header(32) + session_id(2) + client_id_bits(3) + handshake_bit(1)
    if (off + 32 > eff_bits) return empty;
    const uint32_t packed = static_cast<uint32_t>(::ue5::read_bits(buf, pkt_len, off, 32));
    const uint32_t hist_count = (packed & 0xF) + 1;
    if (off + static_cast<size_t>(hist_count) * 32 > eff_bits) return empty;
    for (uint32_t i = 0; i < hist_count; ++i)
        ::ue5::read_bits(buf, pkt_len, off, 32);
    if (off + kCustomFieldBits > eff_bits) return empty;
    off += kCustomFieldBits;
    if (off + 1 > eff_bits) return empty;
    const bool has_pkt_info = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
    if (has_pkt_info) {
        if (off + 10 > eff_bits) return empty;
        ::ue5::read_bits(buf, pkt_len, off, 10);  // jitter
    }
    if (off + 1 > eff_bits) return empty;
    const bool has_srv = ::ue5::read_bits(buf, pkt_len, off, 1) != 0;
    if (has_srv) {
        if (off + 8 > eff_bits) return empty;
        ::ue5::read_bits(buf, pkt_len, off, 8);  // server frame time
    }
    return parse_outgoing_bunches(buf, pkt_len, eff_bits, off);
}

void apply_outgoing_chseq(std::unordered_map<uint32_t, uint16_t>& tracker,
                          const std::vector<OutgoingBunch>& bunches) {
    for (const auto& b : bunches) {
        if (!b.reliable) continue;
        auto& cur = tracker[b.channel];
        if (cur == 0) {
            cur = b.ch_seq;
        } else {
            const uint16_t diff = (b.ch_seq - cur) & 0x3FFu;
            if (diff > 0 && diff < 512) cur = b.ch_seq;
        }
    }
}

}  // namespace aoc::net
