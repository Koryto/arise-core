#pragma once
// Reassembles incoming client-to-server partial bunches per channel.
//
// UE5 splits any bunch larger than MaxBunchBits (7616 bits, 952 bytes) into
// consecutive partial fragments (`bPartial = 1`: `bPartialInitial = 1,
// bPartialFinal = 0` on the first, `0, 0` on any middle fragment, and `0, 1`
// on the last). A skill-tree respec (`USkilltree::HandleRespecConfirmed`,
// `protocol-ref`) sends every refunded rank in one `ServerPurchaseSkillBuild`
// RPC on the pawn channel (~861 bits per rank), which crosses 7616 bits at 9
// ranks (`aoc_tank_skill_tree_respec.pcap` packets 276-277: 16 ranks, 7616 +
// 6203 = 13819 bits across chSeq 751-752). Without reassembly, the first
// fragment failed `read_rpc_block_bounds` (13801 > 7598) and the final
// fragment was skipped as a continuation, dropping the respec outright.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "net/connection/incoming_receipts.h"

namespace aoc::net {

// A reliable chain is put together by channel sequence, not by arrival order: the client sends each fragment
// once, and a fragment whose packet the socket dropped comes again only after the later ones were taken
// (ReliableReceipts, incoming_receipts.h, has refused the repeat of those already). UE's receiver holds a reliable
// bunch that arrives ahead of a missing sequence until the gap fills (`UChannel::ReceivedRawBunch`; the client's
// copy is client_routine, "Too many reliable messages queued", protocol notes); this holds
// the fragments of a chain only, and every other reliable bunch still runs when it arrives.
class InboundPartialBunches {
public:
    static constexpr size_t kMaxBits = 65536;
    static constexpr size_t kMaxChannels = 8;
    // Reliable fragments kept per channel while a chain has a gap: 65536 bits is 9 fragments of 7616 bits, so this
    // holds three whole chains at the cap. A channel that fills it loses what it holds, and the rest of the chain
    // it was in the middle of.
    static constexpr size_t kMaxHeldFragments = 32;

    struct Reassembled {
        std::vector<uint8_t> bytes;
        size_t bits = 0;
    };

    void clear() {
        channels_.clear();
        held_.clear();
        discarding_.clear();
    }
    // A bunch that is not a fragment ends the unreliable chain pending on its channel. It leaves the reliable
    // fragments held alone: those are consecutive by channel sequence however many other bunches run between them.
    void drop(uint32_t channel) { channels_.erase(channel); }

    std::optional<Reassembled> feed(uint32_t channel, bool reliable, uint16_t ch_seq,
                                    bool partial_initial, bool partial_final,
                                    const uint8_t* data, size_t data_len,
                                    size_t bit_start, size_t bit_count) {
        if (bit_count == 0 || bit_count > kMaxBits || bit_start + bit_count > data_len * 8) {
            channels_.erase(channel);
            held_.erase(channel);
            return std::nullopt;
        }
        if (reliable) return feed_reliable(channel, ch_seq, partial_initial, partial_final, data, data_len,
                                           bit_start, bit_count);
        return feed_unreliable(channel, partial_initial, partial_final, data, data_len, bit_start, bit_count);
    }

private:
    struct Fragment {
        uint16_t seq = 0;
        bool initial = false;
        bool final_ = false;
        std::vector<uint8_t> bytes;
        size_t bits = 0;
    };

    static constexpr uint16_t kSequenceMask = ReliableReceipts::kSequenceMask;

    std::optional<Reassembled> feed_unreliable(uint32_t channel, bool partial_initial, bool partial_final,
                                               const uint8_t* data, size_t data_len,
                                               size_t bit_start, size_t bit_count) {
        if (partial_initial) {
            channels_.erase(channel);
            if (partial_final) {
                Reassembled out;
                append_bits(out.bytes, out.bits, data, data_len, bit_start, bit_count);
                return out;
            }
            if (channels_.size() >= kMaxChannels) return std::nullopt;
            Reassembled& pending = channels_[channel];
            append_bits(pending.bytes, pending.bits, data, data_len, bit_start, bit_count);
            return std::nullopt;
        }
        const auto it = channels_.find(channel);
        if (it == channels_.end()) return std::nullopt;
        Reassembled& pending = it->second;
        if (pending.bits + bit_count > kMaxBits) {
            channels_.erase(it);
            return std::nullopt;
        }
        append_bits(pending.bytes, pending.bits, data, data_len, bit_start, bit_count);
        if (!partial_final) return std::nullopt;
        Reassembled out = std::move(pending);
        channels_.erase(it);
        return out;
    }

    std::optional<Reassembled> feed_reliable(uint32_t channel, uint16_t ch_seq, bool partial_initial,
                                             bool partial_final, const uint8_t* data, size_t data_len,
                                             size_t bit_start, size_t bit_count) {
        channels_.erase(channel);  // a reliable bunch ends an unreliable chain on its channel, as drop() does
        // The channel filled its held fragments in the middle of a chain: what is left of that chain goes the same
        // way, up to its final fragment or the first fragment of the next chain. Kept, the fragments after the cap
        // would be held with no head for good: a channel counted toward kMaxChannels, and a stale final fragment
        // that a later chain on the same sequences (1024 on) takes for its own tail.
        if (partial_initial) {
            discarding_.erase(channel);
        } else if (discarding_.count(channel) != 0) {
            if (partial_final) discarding_.erase(channel);
            return std::nullopt;
        }
        if (partial_initial && partial_final) {
            Reassembled out;
            append_bits(out.bytes, out.bits, data, data_len, bit_start, bit_count);
            return out;
        }
        if (held_.find(channel) == held_.end() && held_.size() >= kMaxChannels) return std::nullopt;
        std::vector<Fragment>& held = held_[channel];
        Fragment* slot = nullptr;
        for (Fragment& f : held) {
            if (f.seq == (ch_seq & kSequenceMask)) slot = &f;  // the ring came round: the newer one is the live one
        }
        if (!slot) {
            if (held.size() >= kMaxHeldFragments) {
                held_.erase(channel);
                if (!partial_initial && !partial_final && discarding_.size() < kMaxChannels) {
                    discarding_.insert(channel);
                }
                if (!partial_initial) return std::nullopt;
                return feed_reliable(channel, ch_seq, partial_initial, partial_final, data, data_len, bit_start,
                                     bit_count);  // a first fragment starts over on the emptied channel
            }
            slot = &held.emplace_back();
        }
        slot->seq = static_cast<uint16_t>(ch_seq & kSequenceMask);
        slot->initial = partial_initial;
        slot->final_ = partial_final;
        slot->bytes.clear();
        slot->bits = 0;
        append_bits(slot->bytes, slot->bits, data, data_len, bit_start, bit_count);
        return assemble(channel, held);
    }

    // The chain that starts at an initial fragment is complete when every sequence after it is held up to a final
    // fragment. Each initial fragment is tried, so no state is kept beyond the held fragments themselves.
    std::optional<Reassembled> assemble(uint32_t channel, std::vector<Fragment>& held) {
        for (const Fragment& head : held) {
            if (!head.initial) continue;
            std::vector<size_t> chain{static_cast<size_t>(&head - held.data())};
            size_t bits = head.bits;
            bool whole = false;
            // Ends at a gap, at the next initial fragment or at the final one; the held fragments (at most
            // kMaxHeldFragments, one per sequence) bound the walk.
            for (uint16_t seq = head.seq; !whole;) {
                seq = static_cast<uint16_t>((seq + 1u) & kSequenceMask);
                const auto next = std::find_if(held.begin(), held.end(),
                                               [seq](const Fragment& f) { return f.seq == seq; });
                if (next == held.end() || next->initial) break;  // a gap, or the next chain began
                chain.push_back(static_cast<size_t>(next - held.begin()));
                bits += next->bits;
                whole = next->final_;
            }
            if (!whole) continue;
            // Longer than any RPC the client sends: drop it, as the unreliable path does. It is dropped here, with
            // its final fragment held, and not at the fragment that crossed the limit: the fragments that came
            // after that one would be held with no head for good, a stale final fragment that a later chain on the
            // same sequences (1024 on) takes for its own tail, and a channel counted toward kMaxChannels.
            if (bits > kMaxBits) {
                erase_chain(channel, held, chain);
                return std::nullopt;
            }
            Reassembled out;
            for (const size_t i : chain) {
                append_bits(out.bytes, out.bits, held[i].bytes.data(), held[i].bytes.size(), 0, held[i].bits);
            }
            erase_chain(channel, held, chain);
            return out;
        }
        return std::nullopt;
    }

    void erase_chain(uint32_t channel, std::vector<Fragment>& held, const std::vector<size_t>& chain) {
        size_t index = 0;
        std::erase_if(held, [&](const Fragment&) {
            const size_t i = index++;
            return std::find(chain.begin(), chain.end(), i) != chain.end();
        });
        if (held.empty()) held_.erase(channel);
    }

    static void append_bits(std::vector<uint8_t>& dst, size_t& dst_bits,
                            const uint8_t* src, size_t src_len,
                            size_t src_bit_start, size_t count) {
        dst.resize((dst_bits + count + 7) / 8, 0);
        for (size_t i = 0; i < count; ++i) {
            const size_t sb = src_bit_start + i;
            const size_t sbyte = sb >> 3;
            if (sbyte < src_len && ((src[sbyte] >> (sb & 7)) & 1u)) {
                const size_t db = dst_bits + i;
                dst[db >> 3] |= static_cast<uint8_t>(1u << (db & 7));
            }
        }
        dst_bits += count;
    }

    // Unreliable fragments carry no sequence: they arrive in order or the chain is lost.
    std::unordered_map<uint32_t, Reassembled> channels_;
    std::unordered_map<uint32_t, std::vector<Fragment>> held_;
    std::unordered_set<uint32_t> discarding_;  // channels dropping the rest of a chain that filled held_; see feed_reliable
};

} // namespace aoc::net
