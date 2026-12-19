// The mount ring's edges: which channels belong to it, how many of them there
// are, where it ends, and the two counts (bunches, GUID stride) that ride on it.
#include "net/connection/reliable_resend.h"
#include "net/npc/mount_channels.h"
#include "net/npc/population_channels.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <type_traits>

using aoc::net::is_mount_channel;
using aoc::net::kGmSpawnFirstChannel;
using aoc::net::kLingeringFirstChannel;
using aoc::net::kMountChannelCount;
using aoc::net::kMountChannelsEnd;
using aoc::net::kMountFirstChannel;
using aoc::net::kMountGuidStride;
using aoc::net::kMountSummonBunches;
using aoc::net::kPopulationFirstChannel;
using aoc::net::kRosterFirstChannel;

namespace {

// What net/connection/reliable_resend.h answers of a channel, set by hand.
struct Record {
    std::map<uint32_t, size_t> pending;
    std::set<uint32_t> forgotten;
    size_t pending_on(uint32_t channel) const {
        const auto found = pending.find(channel);
        return found == pending.end() ? 0 : found->second;
    }
    bool ever_forgotten(uint32_t channel) const { return forgotten.count(channel) != 0; }
};

void the_ring_steps_over_unsettled_channels() {
    using aoc::net::next_mount_slot;
    Record record;
    // Nothing waiting: the plain ring, the count's own place.
    for (uint32_t summoned = 0; summoned < 3 * kMountChannelCount; ++summoned) {
        const auto pick = next_mount_slot(summoned, record);
        assert(pick.slot == summoned % kMountChannelCount && pick.skipped == 0 && pick.settled);
    }
    // The ninth summon comes back round to channel 200; its close is still in flight, so it takes 201.
    record.pending[kMountFirstChannel] = 1;
    auto pick = next_mount_slot(kMountChannelCount, record);
    assert(pick.slot == 1 && pick.skipped == 1 && pick.settled);
    // A channel the record let go of unacknowledged is never taken again, however long ago.
    record.forgotten.insert(kMountFirstChannel + 1);
    pick = next_mount_slot(kMountChannelCount, record);
    assert(pick.slot == 2 && pick.skipped == 2 && pick.settled);
    // Wrapping past the end of the ring: 207 waiting, 200 and 201 unsettled, so 202.
    record.pending[kMountChannelsEnd - 1] = 3;
    pick = next_mount_slot(kMountChannelCount - 1, record);
    assert(pick.slot == 2 && pick.skipped == 3 && pick.settled);
    // Once acknowledged a channel is the ring's again.
    record.pending.erase(kMountFirstChannel);
    pick = next_mount_slot(kMountChannelCount - 1, record);
    assert(pick.slot == 0 && pick.skipped == 1 && pick.settled);
    // None of the eight settled: the first that only waits, here the ring's own place, and the caller is told.
    for (uint32_t channel = kMountFirstChannel; channel < kMountChannelsEnd; ++channel) record.pending[channel] = 1;
    pick = next_mount_slot(13, record);
    assert(pick.slot == 13 % kMountChannelCount && pick.skipped == 0 && !pick.settled);
    // Still none settled, and the ring's own place (205) and the next (206) were let go of: a channel that only
    // waits settles once its resend is acknowledged, where a forgotten one may hold a gap on the client that
    // nothing fills, so 207 is taken over them.
    record.forgotten.insert(kMountFirstChannel + 5);
    record.forgotten.insert(kMountFirstChannel + 6);
    pick = next_mount_slot(13, record);
    assert(pick.slot == 7 && pick.skipped == 2 && !pick.settled);
    // Round the end of the ring: 207 let go of too, so 200, which only waits.
    record.forgotten.insert(kMountChannelsEnd - 1);
    pick = next_mount_slot(13, record);
    assert(pick.slot == 0 && pick.skipped == 3 && !pick.settled);
    // All eight let go of: only then the plain ring's place.
    for (uint32_t channel = kMountFirstChannel; channel < kMountChannelsEnd; ++channel) record.forgotten.insert(channel);
    pick = next_mount_slot(13, record);
    assert(pick.slot == 13 % kMountChannelCount && pick.skipped == 0 && !pick.settled);
    // Channels outside the ring are none of its business.
    Record outside;
    outside.pending[kMountFirstChannel - 1] = 5;
    outside.pending[kMountChannelsEnd] = 5;
    outside.forgotten.insert(kMountChannelsEnd);
    pick = next_mount_slot(0, outside);
    assert(pick.slot == 0 && pick.skipped == 0 && pick.settled);
}

// The same ring asked of the real record (net/connection/reliable_resend.h),
// the one GameServer::summon_mount passes it: a channel is unsettled from the
// moment a bunch on it is recorded until the client acknowledges the packet
// that carried it, a loss report hands the bunch back and its resend is
// unsettled again, and a bunch the record lets go of unacknowledged -- a
// resend given up (`abandoned`), or the bound making room -- retires its
// channel for the rest of the connection.
void the_ring_asks_the_real_record() {
    using aoc::net::next_mount_slot;
    using aoc::net::ReliableFragment;
    using aoc::net::ReliableResend;
    const uint8_t bits[2] = {0x5A, 0x01};
    const auto bunch_on = [&](uint32_t channel) { return ReliableFragment::of(channel, bits, 9); };
    const uint32_t first = kMountFirstChannel;   // 200

    ReliableResend record;
    // The close of the mount on 200 goes out in packet 10, and the ninth summon comes round to 200 before the
    // client has said a word about it: 201.
    record.sent(10, bunch_on(first));
    assert(record.pending_on(first) == 1);
    auto pick = next_mount_slot(kMountChannelCount, record);
    assert(pick.slot == 1 && pick.skipped == 1 && pick.settled);
    // The client's report: packet 10 delivered. 200 is the ring's again.
    assert(record.lost(9, 10, {0xFFFFFFFFu}).empty());
    assert(record.pending_on(first) == 0 && !record.ever_forgotten(first));
    pick = next_mount_slot(kMountChannelCount, record);
    assert(pick.slot == 0 && pick.skipped == 0 && pick.settled);

    // A bunch on 200 in packet 11, reported lost (12 delivered, 11 not): handed back, and nothing waits on 200
    // until the resend records it under packet 13 -- from then on it is unsettled again, until 13 is acknowledged.
    record.sent(11, bunch_on(first));
    record.sent(12, bunch_on(first + 2));
    auto back = record.lost(10, 12, {0xFFFFFFFDu});
    assert(back.size() == 1 && back[0].channel == first);
    record.sent(13, back[0]);
    assert(record.pending_on(first) == 1 && record.pending_on(first + 2) == 0);
    pick = next_mount_slot(0, record);
    assert(pick.slot == 1 && pick.skipped == 1 && pick.settled);
    assert(record.lost(12, 13, {0xFFFFFFFFu}).empty());
    pick = next_mount_slot(0, record);
    assert(pick.slot == 0 && pick.skipped == 0 && pick.settled);

    // Lost again, and this time the resend could not go out: given up. 200 may hold a gap on the client that
    // nothing fills any more, so the ring steps over it from now on, however long ago it was.
    record.sent(14, bunch_on(first));
    record.sent(15, bunch_on(first + 3));
    back = record.lost(13, 15, {0xFFFFFFFDu});
    assert(back.size() == 1 && back[0].channel == first);
    record.abandoned(back);
    assert(record.pending_on(first) == 0 && record.ever_forgotten(first));
    for (uint32_t round = 0; round < 3; ++round) {
        pick = next_mount_slot(round * kMountChannelCount, record);
        assert(pick.slot == 1 && pick.skipped == 1 && pick.settled);
    }

    // The bound: a record that keeps one packet forgets 204's bunch, unacknowledged, to make room for 205's.
    // 204 is retired and 205 is waiting, so a summon whose turn is 204 takes 206.
    ReliableResend tight(1);
    tight.sent(1, bunch_on(first + 4));
    tight.sent(2, bunch_on(first + 5));
    assert(tight.ever_forgotten(first + 4) && tight.pending_on(first + 5) == 1);
    pick = next_mount_slot(4, tight);
    assert(pick.slot == 6 && pick.skipped == 2 && pick.settled);
    // A new connection's record (`clear`) forgets all of it.
    tight.clear();
    pick = next_mount_slot(4, tight);
    assert(pick.slot == 4 && pick.skipped == 0 && pick.settled);
}

}  // namespace

int main() {
    // The constants themselves. The header declares them in order
    // (net/npc/mount_channels.h:28-30, 46, 55): the ring starts at 200, is
    // eight wide, and its end is *defined* as first + count, so the three
    // values pin each other and the end is asserted at its traced 208 as
    // well -- a sign change in that definition has to show up here.
    static_assert(std::is_same_v<decltype(kMountFirstChannel), const uint32_t>);
    static_assert(std::is_same_v<decltype(kMountChannelCount), const uint32_t>);
    static_assert(std::is_same_v<decltype(kMountChannelsEnd), const uint32_t>);
    static_assert(std::is_same_v<decltype(kMountSummonBunches), const uint32_t>);
    static_assert(std::is_same_v<decltype(kMountGuidStride), const uint64_t>);
    assert(kMountFirstChannel == 200);
    assert(kMountChannelCount == 8);
    assert(kMountChannelsEnd == 208);
    assert(kMountChannelsEnd == kMountFirstChannel + kMountChannelCount);
    assert(kMountChannelsEnd - 1 == 207);

    // is_mount_channel: `channel >= kMountFirstChannel && channel < kMountChannelsEnd`.
    // The first clause is closed, the second is not, so 200 is in and 208 is
    // out; one off either way is a channel a spawn or a dismount would hand
    // to somebody else. 199 is the channel the fifty-first GM spawn used to
    // land on (npc_spawn_service.cpp:55, counting from 150), which is why
    // NpcSpawnService steps the whole range over instead of shifting it.
    assert(is_mount_channel(kMountFirstChannel) == true);
    assert(is_mount_channel(kMountFirstChannel + 1) == true);
    assert(is_mount_channel(kMountFirstChannel + kMountChannelCount - 1) == true);
    assert(is_mount_channel(kMountFirstChannel - 1) == false);
    assert(is_mount_channel(kMountChannelsEnd) == false);
    assert(is_mount_channel(kMountChannelsEnd + 1) == false);
    assert(is_mount_channel(0) == false);
    assert(is_mount_channel(1) == false);
    assert(is_mount_channel(kGmSpawnFirstChannel) == false);          // 150
    assert(is_mount_channel(kRosterFirstChannel) == false);           // 100
    assert(is_mount_channel(kLingeringFirstChannel) == false);        // 4096
    assert(is_mount_channel(kPopulationFirstChannel) == false);       // 8192
    assert(is_mount_channel(std::numeric_limits<uint32_t>::max()) == false);
    assert(is_mount_channel(kMountChannelsEnd - 2) == true);

    // The ring walked slot by slot: each of the eight is in, and the channel
    // after it is in only while that is not the last slot. A flipped
    // comparison on either end of the half-open range changes this at one
    // slot, and so does a count that is off by one.
    for (uint32_t slot = 0; slot < kMountChannelCount; ++slot) {
        const uint32_t channel = kMountFirstChannel + slot;
        assert(is_mount_channel(channel));
        assert(channel >= kMountFirstChannel);
        assert(channel < kMountChannelsEnd);
        assert(is_mount_channel(channel + 1) == (slot + 1 < kMountChannelCount));
        assert(channel == 200 + slot);
    }

    // The tally over the GM spawns' whole range: exactly the eight, and no
    // more, so a widened range or an `&&` turned into an `||` (which would
    // make everything below 200 and everything at/over 208 a mount channel)
    // cannot pass.
    uint32_t inside = 0;
    for (uint32_t channel = 0; channel < kLingeringFirstChannel; ++channel) {
        if (is_mount_channel(channel)) ++inside;
    }
    assert(inside == kMountChannelCount);
    assert(inside == 8);

    // The ring lies inside the GM spawns' range, which is the whole point of
    // putting it in this header: ClientState::init_sequences clears that range
    // (client_state.h:1107) and never asks is_mount_channel, so the reset
    // forgets the ring's reliable counts only because the ring is inside it.
    // population_channels.h:47 static_asserts exactly this conjunction.
    assert(kGmSpawnFirstChannel <= kMountFirstChannel);
    assert(kMountChannelsEnd <= kLingeringFirstChannel);
    assert(kGmSpawnFirstChannel == 150);
    assert(kLingeringFirstChannel == 4096);
    assert(kPopulationFirstChannel == 8192);
    assert(kLingeringFirstChannel < kPopulationFirstChannel);
    // The roster's hundred entries run from 100, so they reach 199 from there
    // and stop one channel short of the ring (world/npc.h:126 caps the
    // roster at 100; kRosterFirstChannel is its default first channel).
    assert(kRosterFirstChannel == 100);
    assert(kRosterFirstChannel + 100 - 1 == 199);
    assert(kRosterFirstChannel + 100 - 1 == kMountFirstChannel - 1);
    // 150 + 50 = 200: the fifty-first GM spawn is the one that used to land
    // in the ring (npc_spawn_service.cpp:55). 4096 - 150 = 3946 channels of
    // room below the lingering count, minus the eight the ring takes.
    assert(kMountFirstChannel - kGmSpawnFirstChannel == 50);
    assert(kLingeringFirstChannel - kGmSpawnFirstChannel == 3946);
    assert(kLingeringFirstChannel - kGmSpawnFirstChannel - kMountChannelCount == 3938);

    // Four reliable bunches for the common case (mount_channels.h:32-45):
    // the open in two fragments (+0, +1), RiderPtr (+2) and the owner (+3).
    // The dismount's close follows at the count plus one, so a whole
    // summon-then-dismount is five sequences, inside the ten-bit reliable
    // window (test_mount_link_codec.cpp:317 masks with 1023).
    assert(kMountSummonBunches == 4);
    const uint32_t sequences_per_mount = kMountSummonBunches + 1;   // + the close
    assert(sequences_per_mount == 5);
    assert(sequences_per_mount < 1024);
    assert(kMountSummonBunches - 1 == 3);                       // the owner, the last
    assert(kMountSummonBunches > 2);                            // the open is at least +0,+1

    // Thirty-two GUIDs to a slot, so eight slots fill the 256-GUID block
    // exactly (NetGuidAllocator::kBlockSize = 256, protocol/net_guid_allocator.h:136;
    // game_server_inventory.inl:387 static_asserts stride * count <= kBlockSize).
    // A mount's own GUIDs reach MountLayout::kSpan = 24 from its actor
    // (net/npc/npc_emitter.h:192, static_asserted against the stride at
    // game_server_inventory.inl:389), so the last slot's components still fit:
    // 7 * 32 + 24 = 248, eight short of the block's end.
    assert(kMountGuidStride == 32);
    assert(kMountGuidStride * kMountChannelCount == 256);
    assert(kMountGuidStride * (kMountChannelCount - 1) + 24 == 248);
    assert(kMountGuidStride * (kMountChannelCount - 1) + 24 < 256);
    // The last slot ends its run at 248, so eight GUIDs of the block are
    // spare, and a ninth slot would start exactly at the block's end.
    assert(256 - (kMountGuidStride * (kMountChannelCount - 1) + 24) == 8);
    assert(kMountGuidStride * kMountChannelCount == 256);   // and the ring tiles it exactly
    assert(kMountGuidStride > 24);                             // a slot's span fits in it
    assert(kMountGuidStride % kMountChannelCount == 0);        // eight slots tile the block

    // The slot a summon takes (`next_mount_slot`, which GameServer::summon_mount asks with its count and the
    // connection's resend record; test_mount_channel_sends and test_mount_sprint read that call out of the source):
    // the ring's next place, past any channel the client has not acknowledged all of -- the close of the mount just
    // put away among it -- or that the record ever let go of unacknowledged. First against a record set by hand,
    // then against the real one the server passes, driven by sends, loss reports, a resend given up and the bound.
    the_ring_steps_over_unsettled_channels();
    the_ring_asks_the_real_record();

    std::cout << "mount channels: " << kMountFirstChannel << ".."
              << kMountChannelsEnd - 1 << " (" << kMountChannelCount << "), "
              << kMountSummonBunches << " bunches, stride " << kMountGuidStride << "\n";
    return 0;
}
