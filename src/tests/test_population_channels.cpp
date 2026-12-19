// A population channel index is handed out, quarantined behind its close, and
// given back only once the record says the client has everything sent on it --
// and the reserved range it is carved from is the one the wire's channel index
// can still address (net/npc/population_channels.h).
#include "net/npc/population_channels.h"
#include "net/connection/outgoing_chseq_scan.h"
#include "net/connection/reliable_resend.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <vector>

using aoc::net::is_mount_channel;
using aoc::net::kGmSpawnFirstChannel;
using aoc::net::kLingeringFirstChannel;
using aoc::net::kMountChannelsEnd;
using aoc::net::kMountChannelCount;
using aoc::net::kPopulationChannelCapacity;
using aoc::net::kPopulationFirstChannel;
using aoc::net::kRosterFirstChannel;
using aoc::net::PopulationChannelPool;
using aoc::net::ReliableFragment;
using aoc::net::ReliableResend;

// The two answers `reclaim` asks a record for. The header calls the record
// "anything with pending_on(channel) and ever_forgotten(channel)
// (net/connection/reliable_resend.h), so the pool can be tested on its own" --
// this is that anything, with the three states a channel can be left in set by
// hand: waiting, settled, or forgotten.
struct StandInRecord {
    std::map<uint32_t, size_t> waiting;   // channel -> bunches still unacknowledged
    std::set<uint32_t> gaps;              // channels the record let go of unacknowledged

    size_t pending_on(uint32_t channel) const {
        const auto found = waiting.find(channel);
        return found == waiting.end() ? 0 : found->second;
    }
    bool ever_forgotten(uint32_t channel) const { return gaps.count(channel) != 0; }
};

// The bunch header parse_outgoing_bunches reads (outgoing_chseq_scan.h): no
// control, reliable, no partial, a hardcoded ChName, and BunchDataBits through
// the adaptive SerializeInt both sides use. `at` is the header's end, which is
// the walker's eff_bits.
static void write_channel_bunch(std::vector<uint8_t>& bytes, size_t& at, uint32_t channel) {
    ue5::write_bits(bytes.data(), bytes.size(), at, 0, 1);                  // bControl
    ue5::write_bits(bytes.data(), bytes.size(), at, 0, 1);                  // bIsReplicationPaused
    ue5::write_bits(bytes.data(), bytes.size(), at, 1, 1);                  // bReliable
    ue5::write_sip(bytes.data(), bytes.size(), at, channel);                // ChIndex
    ue5::write_bits(bytes.data(), bytes.size(), at, 0, 3);                  // exports / must-map / partial
    ue5::write_bits(bytes.data(), bytes.size(), at, 954, 10);               // ChSequence, a raw 10 bits
    ue5::write_bits(bytes.data(), bytes.size(), at, 1, 1);                  // ChName.bIsHardcoded
    ue5::write_sip(bytes.data(), bytes.size(), at, 102);                   // the EName index
    ue5::write_serialize_int(bytes.data(), bytes.size(), at, 0, ue5::kBunchDataBitsMax);
}

static ReliableFragment bunch_on(uint32_t channel) {
    const uint8_t bits[2] = {0x5A, 0x01};
    return ReliableFragment::of(channel, bits, 9);
}

// ---------------------------------------------------------------------------
// The map of the range below the population, every constant read off the code
// and off what its own comment says of it.
static void the_range_is_the_one_the_code_maps_out() {
    assert(kPopulationFirstChannel == 8192);
    assert(kPopulationChannelCapacity == 32768 - kPopulationFirstChannel);
    assert(kPopulationChannelCapacity == 24576);
    assert(kPopulationFirstChannel + kPopulationChannelCapacity == 32768);
    assert(kLingeringFirstChannel == 4096);
    assert(kGmSpawnFirstChannel == 150);
    assert(kRosterFirstChannel == 100);
    assert(aoc::net::kMountFirstChannel == 200);
    assert(kMountChannelCount == 8 && kMountChannelsEnd == 208);

    // The header's own static_asserts, checked as values.
    assert(kRosterFirstChannel < kGmSpawnFirstChannel);
    assert(kGmSpawnFirstChannel < kLingeringFirstChannel);
    assert(kLingeringFirstChannel < kPopulationFirstChannel);
    assert(kGmSpawnFirstChannel <= aoc::net::kMountFirstChannel);
    assert(kMountChannelsEnd <= kLingeringFirstChannel);

    // "That leaves 3,938 GM spawns and 4,096 zones a connection, which no
    // session spends" -- the GM spawns' count steps over the mount ring's
    // eight, the lingering zones' does not start below it.
    assert(kLingeringFirstChannel - kGmSpawnFirstChannel - kMountChannelCount == 3938);
    assert(kPopulationFirstChannel - kLingeringFirstChannel == 4096);
    // "the roster validator (world/npc.h) accepts up to 100 entries, which
    // reaches channel 199 from here" -- and 199 is the last channel below the
    // mount ring, so the roster's reach stops one short of it.
    assert(kRosterFirstChannel + 100 - 1 == 199);
    assert(kRosterFirstChannel + 100 - 1 < aoc::net::kMountFirstChannel);
    // The two one-way counts: neither can reach the other.
    assert(is_mount_channel(kMountChannelsEnd - 1) && !is_mount_channel(kMountChannelsEnd));
    assert(!is_mount_channel(kPopulationFirstChannel));
}

// ---------------------------------------------------------------------------
// acquire: the first index, the run up the range, and both sides of its end.
static void an_index_is_taken_from_the_bottom_and_the_range_then_runs_out() {
    PopulationChannelPool pool;
    assert(pool.open() == 0 && pool.closing() == 0 && pool.retired() == 0 && pool.stranded() == 0);
    assert(pool.channel_of(1) == 0);
    assert(pool.may_open(1) && !pool.is_closing(1) && !pool.is_stranded(1));

    const uint32_t first = pool.acquire(1);
    assert(first == 8192);
    assert(first == kPopulationFirstChannel);
    assert(pool.acquire(1) == first);   // the actor keeps what it has: no second index
    assert(pool.open() == 1);
    assert(pool.channel_of(1) == first);
    assert(pool.acquire(2) == kPopulationFirstChannel + 1);
    assert(pool.acquire(3) == kPopulationFirstChannel + 2);

    // Every remaining index, one actor apiece, each the next one up.
    for (uint64_t actor = 4; actor <= kPopulationChannelCapacity; ++actor)
        assert(pool.acquire(actor) == kPopulationFirstChannel + actor - 1);
    assert(pool.open() == kPopulationChannelCapacity);
    const uint32_t last = kPopulationFirstChannel + kPopulationChannelCapacity - 1;
    assert(last == 32767);
    assert(pool.channel_of(kPopulationChannelCapacity) == last);

    // One past the end: zero, and nothing given away by asking.
    assert(pool.acquire(kPopulationChannelCapacity + 1) == 0);
    assert(pool.open() == kPopulationChannelCapacity);
    assert(pool.acquire(1) == first);   // an actor already open keeps its index

    // Closing is not free: the run is still out until the close is acknowledged.
    pool.release(1);
    assert(pool.closing() == 1 && pool.open() == kPopulationChannelCapacity - 1);
    assert(pool.acquire(kPopulationChannelCapacity + 1) == 0);
    assert(pool.reclaim(StandInRecord{}) == 1);
    assert(pool.closing() == 0);
    assert(pool.acquire(kPopulationChannelCapacity + 1) == first);
    assert(pool.channel_of(kPopulationChannelCapacity + 1) == first);
    assert(pool.open() == kPopulationChannelCapacity);
}

// ---------------------------------------------------------------------------
// release/abandon: the two early returns that take no index, and the two
// states an actor is left in.
static void a_release_quarantines_and_an_abandon_strands() {
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    assert(a == kPopulationFirstChannel);
    pool.abandon(1);
    assert(pool.retired() == 1 && pool.stranded() == 1);
    assert(pool.is_stranded(1) && !pool.is_closing(1) && !pool.may_open(1));
    assert(pool.channel_of(1) == 0);
    assert(pool.open() == 0 && pool.closing() == 0);
    assert(pool.acquire(1) == 0);
    // The index is gone for good: the next actor steps over it, not onto it.
    assert(pool.acquire(2) == kPopulationFirstChannel + 1);
    assert(pool.acquire(1) == 0);
    // Neither of the two early returns, on an actor with nothing open:
    pool.abandon(1);
    pool.abandon(99);
    pool.release(99);
    assert(pool.retired() == 1 && pool.stranded() == 1);
    assert(pool.closing() == 0);
}

// ---------------------------------------------------------------------------
// reclaim: the forgotten branch first, then the settled one, then the channel
// that must stay.
static void reclaim_retires_what_was_forgotten_and_frees_what_was_acked() {
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    const uint32_t b = pool.acquire(2);
    const uint32_t c = pool.acquire(3);
    assert(a == kPopulationFirstChannel && b == kPopulationFirstChannel + 1 &&
           c == kPopulationFirstChannel + 2);
    pool.release(1);
    pool.release(2);
    pool.release(3);
    assert(pool.closing() == 3 && pool.open() == 0);

    StandInRecord record;
    record.waiting[b] = 2;      // the close is still in flight
    record.waiting[c] = 0;      // the client has everything on this index
    record.gaps.insert(a);       // forgotten, and nothing pending on it either
    // Forgotten is asked first, so a settled-and-forgotten index is retired,
    // not freed -- and only the settled one counts towards the return.
    assert(pool.reclaim(record) == 1);
    assert(pool.retired() == 1 && pool.stranded() == 1);
    assert(pool.is_stranded(1) && !pool.may_open(1) && pool.acquire(1) == 0);
    assert(pool.is_closing(2) && !pool.is_stranded(2));
    assert(!pool.is_closing(3) && pool.may_open(3));
    assert(pool.closing() == 1 && pool.open() == 0);

    // The settled index is on the free list, and is handed out ahead of the
    // next unused one -- the forgotten one is not there to be handed out.
    assert(pool.acquire(4) == c);
    assert(pool.acquire(5) == kPopulationFirstChannel + 3);

    // The channel that had to stay, once its close is acknowledged too.
    record.waiting[b] = 0;
    assert(pool.reclaim(record) == 1);
    assert(pool.closing() == 0 && pool.retired() == 1);
    assert(!pool.is_closing(2) && pool.may_open(2));
    assert(pool.acquire(2) == b);

    // Two settled indices freed at once: the free list is a stack, so the two
    // come back in an order of its own -- which one is first is not this test's
    // to say, but both are, and only once each.
    const uint32_t d = pool.acquire(6);
    const uint32_t e = pool.acquire(7);
    pool.release(6);
    pool.release(7);
    assert(pool.closing() == 2);
    assert(pool.reclaim(StandInRecord{}) == 2);
    assert(pool.closing() == 0);
    const uint32_t back_first = pool.acquire(8);
    const uint32_t back_second = pool.acquire(9);
    assert(back_first != back_second);
    assert((back_first == d && back_second == e) || (back_first == e && back_second == d));
}

// ---------------------------------------------------------------------------
// The same three states, asked of the real record (net/connection/
// reliable_resend.h): its bound forgetting a channel is the case the pool
// retires on, and an acknowledged one is the case it frees on.
static void the_real_record_drives_the_same_three_outcomes() {
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    assert(a == kPopulationFirstChannel);
    ReliableResend record;
    record.sent(10, bunch_on(a));               // the close, in flight
    pool.release(1);
    assert(record.pending_on(a) == 1);
    assert(pool.reclaim(record) == 0);
    assert(pool.is_closing(1) && pool.closing() == 1);
    // The report says the packet carrying it was delivered: the channel is
    // settled, and nothing of it was forgotten.
    assert(record.lost(9, 10, {0xFFFFFFFFu}).empty());
    assert(record.pending_on(a) == 0 && !record.ever_forgotten(a));
    assert(pool.reclaim(record) == 1);
    assert(!pool.is_closing(1) && pool.may_open(1));

    // A record bound to one packet forgets the previous channel's bunches to
    // make room for the next packet, whatever the client said about them.
    // Actor 2 takes the index just freed above, not the next unused one.
    const uint32_t b = pool.acquire(2);
    const uint32_t c = pool.acquire(3);
    assert(b == a && c == kPopulationFirstChannel + 1);
    ReliableResend tight(1);
    tight.sent(1, bunch_on(b));
    tight.sent(2, bunch_on(c));
    assert(tight.ever_forgotten(b));
    assert(tight.pending_on(b) == 0);
    assert(!tight.ever_forgotten(c) && tight.pending_on(c) == 1);
    pool.release(2);
    pool.release(3);
    // b is forgotten and pending nothing, so it retires; c is still held.
    assert(pool.reclaim(tight) == 0);
    assert(pool.retired() == 1 && pool.stranded() == 1);
    assert(pool.is_stranded(2) && !pool.is_closing(2));
    assert(pool.is_closing(3) && pool.closing() == 1);
    assert(pool.acquire(2) == 0);
    // c, acknowledged, goes back instead.
    assert(tight.lost(1, 2, {0xFFFFFFFFu}).empty());
    assert(pool.reclaim(tight) == 1);
    assert(pool.retired() == 1 && pool.closing() == 0);
    assert(pool.acquire(4) == c);
    // The retired index is stepped over for good: 8192 is behind next_ now.
    assert(pool.acquire(5) == kPopulationFirstChannel + 2);
}

// ---------------------------------------------------------------------------
// clear: a new connection's channel array is fresh, so every index the old one
// burned is addressable again.
static void a_new_connection_starts_the_range_again() {
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    const uint32_t b = pool.acquire(2);
    assert(a == kPopulationFirstChannel && b == kPopulationFirstChannel + 1);
    pool.release(1);
    pool.abandon(2);
    assert(pool.reclaim(StandInRecord{}) == 1);
    assert(pool.open() == 0 && pool.closing() == 0);
    assert(pool.retired() == 1 && pool.stranded() == 1);
    assert(pool.acquire(3) == a);          // the freed index, ahead of next_
    pool.clear();
    assert(pool.open() == 0 && pool.closing() == 0);
    assert(pool.retired() == 0 && pool.stranded() == 0);
    assert(!pool.is_closing(1) && !pool.is_stranded(2));
    assert(pool.may_open(1) && pool.may_open(2));
    assert(pool.channel_of(1) == 0);
    assert(pool.acquire(2) == kPopulationFirstChannel);
    assert(pool.acquire(1) == kPopulationFirstChannel + 1);
}

// ---------------------------------------------------------------------------
// The wire: an index this pool hands out is a ChIndex the bunch reader reads
// back unchanged, at the top of the range as well as at the bottom, and the
// first index the pool will not hand out is the one the reader refuses.
static void an_index_handed_out_is_the_one_the_wire_carries() {
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    const uint32_t top = kPopulationFirstChannel + kPopulationChannelCapacity - 1;
    assert(a == kPopulationFirstChannel);
    assert(aoc::net::kMaxValidOutgoingChannel == top);
    assert(top == 32767);

    std::vector<uint8_t> bytes(32, 0);
    size_t at = 0;
    write_channel_bunch(bytes, at, a);
    const auto parsed = aoc::net::parse_outgoing_bunches(bytes.data(), bytes.size(), at, 0);
    assert(parsed.size() == 1);
    assert(parsed[0].channel == a);
    assert(parsed[0].reliable && !parsed[0].close && parsed[0].ch_seq == 954);
    assert(parsed[0].bunch_data_bits == 0);

    // The same for the last index of the range.
    std::vector<uint8_t> last_bytes(32, 0);
    size_t last_at = 0;
    write_channel_bunch(last_bytes, last_at, top);
    const auto last_parsed =
        aoc::net::parse_outgoing_bunches(last_bytes.data(), last_bytes.size(), last_at, 0);
    assert(last_parsed.size() == 1);
    assert(last_parsed[0].channel == top);

    // One past the range is the reader's first invalid channel, so the pool's
    // last index and it are the same pair of edges: the range's top one can
    // still be addressed, the next one up cannot reach the wire.
    const uint32_t past = kPopulationFirstChannel + kPopulationChannelCapacity;
    assert(past == 32768 && past == aoc::net::kMaxValidOutgoingChannel + 1);
    std::vector<uint8_t> past_bytes(32, 0);
    size_t past_at = 0;
    write_channel_bunch(past_bytes, past_at, past);
    assert(aoc::net::parse_outgoing_bunches(past_bytes.data(), past_bytes.size(), past_at, 0).empty());

    // ChIndex is a SerializeIntPacked, so the index crosses the wire in one
    // byte per seven bits: 8192 takes two, 32767 three.
    std::vector<uint8_t> sip_bytes(10, 0);
    size_t sip_at = 0;
    ue5::write_sip(sip_bytes.data(), sip_bytes.size(), sip_at, a);
    size_t sip_read = 0;
    assert(ue5::read_sip(sip_bytes.data(), sip_bytes.size(), sip_read) == a);
    assert(sip_read == sip_at);
    assert(sip_at == 16);
    size_t top_at = 0;
    ue5::write_sip(sip_bytes.data(), sip_bytes.size(), top_at, top);
    size_t top_read = 0;
    assert(ue5::read_sip(sip_bytes.data(), sip_bytes.size(), top_read) == top);
    assert(top_read == top_at);
    assert(top_at == 24);

    // No index of the population range is a mount's.
    assert(!is_mount_channel(a) && !is_mount_channel(top));
}

int main() {
    the_range_is_the_one_the_code_maps_out();
    an_index_is_taken_from_the_bottom_and_the_range_then_runs_out();
    a_release_quarantines_and_an_abandon_strands();
    reclaim_retires_what_was_forgotten_and_frees_what_was_acked();
    the_real_record_drives_the_same_three_outcomes();
    a_new_connection_starts_the_range_again();
    an_index_handed_out_is_the_one_the_wire_carries();
    std::cout << "population channels: " << kPopulationFirstChannel << ".."
              << (kPopulationFirstChannel + kPopulationChannelCapacity - 1) << " ("
              << kPopulationChannelCapacity << " indices), roster "
              << kRosterFirstChannel << ", GM spawns " << kGmSpawnFirstChannel
              << ", lingering " << kLingeringFirstChannel << "\n";
    return 0;
}
