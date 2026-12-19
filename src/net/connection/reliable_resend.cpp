// Holds the bodies moved out of reliable_resend.h.
// The header's own file comment explains the thing.
#include "net/connection/reliable_resend.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace aoc::net {

size_t ReliableResend::sent(uint16_t packet_seq, ReliableFragment fragment) {
        packet_seq &= kSequenceMask;
        fragment.packet_seq = packet_seq;
        size_t forgotten = 0;
        auto found = records_.find(packet_seq);
        if (found == records_.end()) {
            // Room first, then the new record. `order_` keeps every sequence
            // it was given, including those `lost()` has since acknowledged
            // and erased, so it is always full once 2048 packets have gone
            // out; making room *after* the insert could erase the record just
            // made, when the front entry is an acknowledged packet whose
            // sequence has come round again -- and `found` would then point
            // at nothing.
            while (!order_.empty() && order_.size() >= capacity_) {
                forgotten += forget(order_.front());
                order_.pop_front();
            }
            const uint64_t serial = ++serial_;
            order_.push_back({packet_seq, serial});
            found = records_.emplace(packet_seq, Record{serial, {}}).first;
        }
        if (!fragment.marker()) {
            if (!fragment.original_serial) fragment.original_serial = found->second.serial;
            ++pending_by_channel_[fragment.channel];
        }
        found->second.fragments.push_back(std::move(fragment));
        return forgotten;
    }

bool ReliableResend::pending_through(uint32_t channel, uint64_t checkpoint) const {
    for (const auto& [sequence, record] : records_)
        for (const auto& fragment : record.fragments)
            if (!fragment.marker() && fragment.channel == channel && fragment.original_serial <= checkpoint)
                return true;
    return false;
}

std::vector<ReliableFragment> ReliableResend::lost(uint16_t previous, uint16_t acked,
                                       const std::vector<uint32_t>& history,
                                       std::vector<std::pair<uint16_t, bool>>* trace) {
        std::vector<ReliableFragment> out;
        const int32_t count = difference(acked, previous);
        if (count <= 0) return out;
        if (count > kLongestReport) {
            // Not believed as a report, so nothing in it is resent -- and the
            // record cannot be read against it any more either, so it goes.
            // Counted as it goes, like the bound's evictions: a client that
            // stops sending while we keep sending can come back with a jump
            // like this long before it could fill the bound -- every packet
            // counts toward the jump, only those with a reliable bunch toward
            // the bound: about a minute against half an hour at the rates of
            // docs/wire-format.md section 18 -- and this used to drop
            // everything unacknowledged without a word.
            // `evicted_` itself stays: a count still waiting out the
            // warning's rate limit is not lost with the records.
            for (const auto& entry : order_) forget(entry);
            records_.clear();
            order_.clear();
            pending_by_channel_.clear();
            return out;
        }
        // As FNetPacketNotify::ProcessReceivedAcks walks them: from the
        // packet after `previous` up to `acked`, the history index being the
        // distance back from `acked`.
        for (int32_t index = count - 1; index >= 0; --index) {
            const auto seq = static_cast<uint16_t>((acked - index) & kSequenceMask);
            const auto found = records_.find(seq);
            const bool has_record = found != records_.end();
            const bool is_lost = !delivered(history, static_cast<size_t>(index));
            if (trace && is_lost) trace->emplace_back(seq, has_record);
            if (!has_record) continue;
            // Delivered or handed back, the record no longer holds these for
            // their channel. What is handed back is held again when the
            // caller records it under the packet that carries it next.
            for (const auto& fragment : found->second.fragments) unhold(fragment);
            if (is_lost)
                for (auto& fragment : found->second.fragments) out.push_back(std::move(fragment));
            records_.erase(found);
        }
        return out;
    }

void ReliableResend::abandoned(std::span<const ReliableFragment> fragments) {
        size_t count = 0;
        for (const auto& fragment : fragments) {
            if (fragment.marker()) continue;
            ++count;
            ++evicted_.channels[fragment.channel];
            forgotten_channels_.insert(fragment.channel);
        }
        if (!count) return;
        ++evicted_.packets;
        evicted_.fragments += count;
    }

void ReliableResend::clear() {
        records_.clear();
        order_.clear();
        evicted_ = {};
        pending_by_channel_.clear();
        forgotten_channels_.clear();
    }

bool ReliableResend::delivered(const std::vector<uint32_t>& history, size_t index) {
        if (index >= kHistoryBits) return false;
        const size_t word = index / 32;
        if (word >= history.size()) return false;
        return (history[word] >> (index % 32)) & 1u;
    }

size_t ReliableResend::forget(const Entry& entry) {
        const auto found = records_.find(entry.sequence);
        if (found == records_.end() || found->second.serial != entry.serial) return 0;
        size_t count = 0;
        for (const auto& fragment : found->second.fragments) {
            // A marker forgotten is a captured packet whose loss would only
            // have been logged; no channel waits on it.
            if (fragment.marker()) continue;
            ++count;
            ++evicted_.channels[fragment.channel];
            forgotten_channels_.insert(fragment.channel);
            unhold(fragment);
        }
        if (count) ++evicted_.packets;
        evicted_.fragments += count;
        records_.erase(found);
        return count;
    }

void ReliableResend::unhold(const ReliableFragment& fragment) {
        if (fragment.marker()) return;
        const auto found = pending_by_channel_.find(fragment.channel);
        if (found == pending_by_channel_.end()) return;
        if (--found->second == 0) pending_by_channel_.erase(found);
    }

size_t ResendOutcome::sent_count() const {
        size_t total = 0;
        for (const auto& [channel, count] : sent) total += count;
        return total;
    }

} // namespace aoc::net
