// Holds the bodies moved out of incoming_receipts.h.
// The header's own file comment explains the thing.
#include "net/connection/incoming_receipts.h"

namespace aoc::net {

void PacketReceipts::reset(uint16_t newest) {
    newest_ = newest & kSequenceMask;
    received_.set();
}

void PacketReceipts::record(uint16_t seq) {
    seq &= kSequenceMask;
    const uint16_t ahead = (seq - newest_) & kSequenceMask;
    if (ahead == 0) return;   // a repeat of the newest
    if (ahead < (kSequenceMask + 1) / 2) {
        // Newer: everything shifts back by `ahead`, the skipped ones arrive clear.
        received_ = ahead >= kHistoryBits ? std::bitset<kHistoryBits>() : received_ << ahead;
        received_.set(0);
        newest_ = seq;
        return;
    }
    const uint16_t behind = (newest_ - seq) & kSequenceMask;
    if (behind < kHistoryBits) received_.set(behind);
}

uint32_t PacketReceipts::word(size_t index) const {
    if (index * 32 >= kHistoryBits) return 0xFFFFFFFFu;
    uint32_t out = 0;
    for (size_t bit = 0; bit < 32; ++bit) {
        const size_t at = index * 32 + bit;
        if (at < kHistoryBits && received_.test(at)) out |= 1u << bit;
    }
    return out;
}

bool ReliableReceipts::take(uint32_t channel, uint16_t ch_seq) {
    ch_seq &= kSequenceMask;
    if (channels_.size() >= kMaxChannels && !channels_.contains(channel)) return true;
    auto [it, first] = channels_.try_emplace(channel);
    Window& window = it->second;
    if (first) {
        window.newest = ch_seq;
        window.taken.set(ch_seq);
        return true;
    }
    const uint16_t ahead = (ch_seq - window.newest) & kSequenceMask;
    if (ahead != 0 && ahead < (kSequenceMask + 1) / 2) {
        // Moving on: the sequences that come into the "ahead" half (newest + 512 .. newest + ahead + 511) were
        // taken one ring ago, so they are cleared and arrive as new again; the ahead half is always clear.
        for (uint16_t step = 1; step <= ahead; ++step)
            window.taken.reset((window.newest + step + kSequenceMask / 2) & kSequenceMask);
        window.newest = ch_seq;
    }
    if (window.taken.test(ch_seq)) return false;
    window.taken.set(ch_seq);
    return true;
}

}  // namespace aoc::net
