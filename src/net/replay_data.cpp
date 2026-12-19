// Holds the bodies moved out of replay_data.h.
// The header's own file comment explains the thing.
#include "net/replay_data.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <fstream>

bool ReplayData::load(const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            spdlog::error("[Replay] Cannot open: {}", path);
            return false;
        }

        uint32_t magic, version, count;
        file.read(reinterpret_cast<char*>(&magic), 4);
        file.read(reinterpret_cast<char*>(&version), 4);
        file.read(reinterpret_cast<char*>(&count), 4);

        if (magic != MAGIC || version != 1) {
            spdlog::error("[Replay] Invalid file: magic=0x{:08X} ver={}", magic, version);
            return false;
        }

        file.read(reinterpret_cast<char*>(server_custom_field), 6);
        file.read(reinterpret_cast<char*>(client_custom_field), 6);
        file.read(reinterpret_cast<char*>(&session_id), 1);
        file.read(reinterpret_cast<char*>(&client_id), 1);
        file.read(reinterpret_cast<char*>(&initial_seq), 2);
        file.read(reinterpret_cast<char*>(&initial_ack), 2);

        // Reserved
        char reserved[4];
        file.read(reserved, 4);

        packet_count = count;
        packets.resize(count);

        uint32_t loaded = 0;
        for (uint32_t i = 0; i < count; ++i) {
            auto& p = packets[i];
            uint16_t raw_size;
            file.read(reinterpret_cast<char*>(&p.timestamp_ms), 4);
            file.read(reinterpret_cast<char*>(&raw_size), 2);
            file.read(reinterpret_cast<char*>(&p.original_seq), 2);
            file.read(reinterpret_cast<char*>(&p.original_ack), 2);
            file.read(reinterpret_cast<char*>(&p.bunch_start_bit), 2);
            file.read(reinterpret_cast<char*>(&p.bunch_bits), 2);
            file.read(reinterpret_cast<char*>(&p.has_pkt_info), 1);
            file.read(reinterpret_cast<char*>(&p.has_srv_frame), 1);
            file.read(reinterpret_cast<char*>(&p.frame_time), 1);
            file.read(reinterpret_cast<char*>(&p.jitter), 2);
            file.read(reinterpret_cast<char*>(&p.hist_count), 1);
            if (file.fail()) {
                spdlog::error("[Replay] EOF reading packet #{} metadata", i);
                break;
            }
            if (raw_size == 0 || raw_size > 65000) {
                spdlog::warn("[Replay] Pkt #{}: suspicious raw_size={}, skipping", i, raw_size);
                packets.resize(i);
                break;
            }
            p.raw.resize(raw_size);
            file.read(reinterpret_cast<char*>(p.raw.data()), raw_size);
            if (file.fail()) {
                spdlog::error("[Replay] EOF reading packet #{} raw data ({}B)", i, raw_size);
                packets.resize(i);
                break;
            }
            // Log first few packets for sanity check
            if (i < 3) {
                spdlog::info("[Replay]  Pkt[{}]: raw={}B seq={} bsb={} bb={} hasSrv={}",
                             i, raw_size, p.original_seq, p.bunch_start_bit,
                             p.bunch_bits, (int)p.has_srv_frame);
            }
            ++loaded;
        }

        spdlog::info("[Replay] Loaded {}/{} packets from {} "
                     "(initSeq={} custom={:02x}{:02x}{:02x}{:02x}{:02x}{:02x})",
                     loaded, count, path, initial_seq,
                     server_custom_field[0], server_custom_field[1],
                     server_custom_field[2], server_custom_field[3],
                     server_custom_field[4], server_custom_field[5]);
        return true;
}

bool ReplayData::patch_archetype_id(uint64_t archetype_id) {
        if (packets.size() <= kArchetypePacketIndex) {
            spdlog::warn("[Replay] patch_archetype_id: packet index {} out "
                         "of range (have {})", kArchetypePacketIndex,
                         packets.size());
            return false;
        }
        if (archetype_id == 0) {
            spdlog::info("[Replay] patch_archetype_id: id=0, no patch");
            return false;
        }
        auto& pkt = packets[kArchetypePacketIndex];
        const size_t need = std::max(kArchetypeBit1, kArchetypeBit2) + kArchetypeBits;
        if (pkt.raw.size() * 8 < need) {
            spdlog::warn("[Replay] patch_archetype_id: packet too small "
                         "({}B, need {} bits)", pkt.raw.size(), need);
            return false;
        }
        const uint16_t value = static_cast<uint16_t>(archetype_id & 0xFFFF);

        auto splice_u16 = [&](size_t start_bit) {
            for (size_t i = 0; i < kArchetypeBits; ++i) {
                const int    src_bit = (value >> i) & 1;
                const size_t dbit    = start_bit + i;
                const uint8_t mask   = static_cast<uint8_t>(1u << (dbit & 7));
                if (src_bit) pkt.raw[dbit >> 3] |=  mask;
                else         pkt.raw[dbit >> 3] &= static_cast<uint8_t>(~mask);
            }
        };

        // Read the original value for logging (either of the two; both
        // should match).
        uint16_t original = 0;
        for (size_t i = 0; i < kArchetypeBits; ++i) {
            const size_t bp = kArchetypeBit1 + i;
            original |= static_cast<uint16_t>(((pkt.raw[bp >> 3] >> (bp & 7)) & 1) << i);
        }
        splice_u16(kArchetypeBit1);
        splice_u16(kArchetypeBit2);

        spdlog::info("[Replay] patch_archetype_id: {} -> {} "
                     "in pkt[{}] @ bits {} and {}",
                     original, value, kArchetypePacketIndex,
                     kArchetypeBit1, kArchetypeBit2);
        return true;
}
