// NpcRootMotionFeed (net/npc/npc_root_motion_feed.h): what a creature's movement update carries of
// ACharacter::RepRootMotion, per creature and per watching client, against a fake INpcRootMotionSink that
// records every question and can be told to fail:
//
//   * no feed, no block; the first update of a use to a watcher carries the montage's reference (h40, h41),
//     later ones to that watcher do not, and the next watcher's first one does;
//   * the block's Position is the seconds since the montage began (never negative), the creature's own
//     x, y, z, yaw, vx and vy pass through and vz is 0;
//   * the montage's end, `end` and `begin` of another creature each drop a feed; `active` says so;
//   * a failed export is no block at all, the watcher is asked again with the next update, and then gets it;
//   * a new use tells every watcher again, the same use again does not, and it moves the clock;
//   * the same use again after its montage is over (an old feed that never reached `end`; a creature's use
//     numbers start again when it is made again) is a new swing: every watcher is told again;
//   * the struct the feed returns is what rep_root_motion_codec.h writes: the first update's block is longer
//     than a later one by exactly h40's and h41's bits.
//
// The suite builds with -DNDEBUG, so <cassert> would compile to nothing; the next lines turn it back on.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/npc/npc_root_motion_feed.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rep_root_motion_codec.h"

#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

using aoc::abilities::CastSectionCatalog;
using aoc::net::INpcRootMotionSink;
using aoc::net::NpcMontageClock;
using aoc::net::NpcRootMotionFeed;
using aoc::net::npc_montage_position;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::RepRootMotion;
using Clock = std::chrono::steady_clock;
using Montage = CastSectionCatalog::Montage;

namespace {

constexpr uint64_t kLeaper = 42, kDasher = 43, kBystander = 44;

const Montage kLeap{"Test_Leap_Montage", "/Game/Test/Test_Leap_Montage"};
const Montage kDash{"Test_Dash_Montage", "/Game/Test/Test_Dash_Montage"};

std::chrono::milliseconds ms(int64_t count) { return std::chrono::milliseconds(count); }

/// Answers every question with a GUID of its own (ObjectId 1000 + the number of questions so far), and
/// remembers who was asked about what.
struct FakeSink final : INpcRootMotionSink {
    std::vector<std::string> asked;      // the watcher of every call, in order
    std::vector<std::string> montages;   // the montage's name of every call
    bool fail = false;

    std::optional<FIntrepidNetworkGUID> montage_for(const std::string& watcher, const Montage& montage) override {
        asked.push_back(watcher);
        montages.push_back(montage.name);
        if (fail) return std::nullopt;
        FIntrepidNetworkGUID guid;
        guid.ObjectId = 1000 + asked.size();
        return guid;
    }
};

struct Fixture {
    FakeSink sink;
    NpcRootMotionFeed feed{sink};
    const Clock::time_point t0 = Clock::now();

    /// An update of `actor` for `watcher` at `now`, at a fixed place.
    std::optional<RepRootMotion> update(uint64_t actor, const std::string& watcher, Clock::time_point now) {
        return feed.attach(actor, watcher, now, -645801.44, 524344.98, 13747.32, 172.5, -873.8, 104.4);
    }
};

std::string bits_of(const BunchWriter& writer) {
    std::string out;
    for (size_t i = 0; i < writer.bit_pos(); ++i) out.push_back(((writer.data()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return out;
}

// 1. no feed, no block.
void test_no_feed_no_block() {
    Fixture f;
    assert(!f.update(kLeaper, "A", f.t0) && "an actor that never began has no block");
    assert(!f.feed.active(kLeaper, f.t0) && "an actor that never began is not active");
    assert(f.sink.asked.empty() && "no feed, so the sink is not asked");
}

// 2. the first update of a use to a watcher carries the montage; the second to it does not; the next watcher's does.
void test_first_update_per_watcher() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    assert(f.feed.active(kLeaper, f.t0) && "begun, so active");

    const auto first = f.update(kLeaper, "A", f.t0 + ms(100));
    assert(first && "the first update to A carries a block");
    assert(first->animation && "the first update to A carries the montage's reference");
    assert(first->animation->ObjectId == 1001 && "the reference is the one the sink gave for A");
    assert(first->active && "bIsActive is set");

    const auto second = f.update(kLeaper, "A", f.t0 + ms(200));
    assert(second && "the second update to A carries a block");
    assert(!second->animation && "the second update to A carries no reference");

    const auto other = f.update(kLeaper, "B", f.t0 + ms(200));
    assert(other && other->animation && "the first update to B carries the reference");
    assert(other->animation->ObjectId == 1002 && "B's reference is the one the sink gave for B");

    assert((f.sink.asked == std::vector<std::string>{"A", "B"}) && "the sink was asked once per watcher");
    assert(f.sink.montages[0] == kLeap.name && f.sink.montages[1] == kLeap.name && "and about the montage begun");
}

// 3. Position is the seconds since the montage began; the creature's own values pass through.
void test_position_and_pass_through() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);

    const auto block = f.feed.attach(kLeaper, "A", f.t0 + ms(250), -645801.44, 524344.98, 13747.32, 172.5, -873.8,
                                     104.4);
    assert(block && "a block 250 ms in");
    assert(block->position == 0.25f && "Position is 0.25 s");
    assert(block->x == -645801.44 && block->y == 524344.98 && block->z == 13747.32 && "x, y and z pass through");
    assert(block->yaw_deg == 172.5 && "the yaw passes through");
    assert(block->vx == -873.8 && block->vy == 104.4 && "vx and vy pass through");
    assert(block->vz == 0.0 && "default vz is 0");

    const auto with_vz = f.feed.attach(kLeaper, "A", f.t0 + ms(300), -645801.44, 524344.98, 13747.32, 172.5, -873.8,
                                       104.4, 425.5);
    assert(with_vz && with_vz->vz == 425.5 && "explicit vz passes through");

    // The clock itself: seconds since `began`, and 0 before it.
    const NpcMontageClock clock{f.t0, 1.5};
    assert(npc_montage_position(clock, f.t0 + ms(250)) == 0.25);
    assert(npc_montage_position(clock, f.t0) == 0.0);
    assert(npc_montage_position(clock, f.t0 - ms(250)) == 0.0 && "a `now` before `began` is 0, not negative");

    // A swing that begins ahead of the update: the block says 0.
    Fixture ahead;
    ahead.feed.begin(kLeaper, 7, kLeap, ahead.t0 + ms(500), 1.5);
    const auto early = ahead.update(kLeaper, "A", ahead.t0);
    assert(early && early->position == 0.0f && "an update before `began` carries Position 0");
}

// 4. at began + ends_s and after: no block, not active, and the feed is gone.
void test_the_montage_ends() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    assert(f.update(kLeaper, "A", f.t0 + ms(1499)) && "a block just before the end");
    assert(f.feed.active(kLeaper, f.t0 + ms(1499)) && "active just before the end");

    assert(!f.feed.active(kLeaper, f.t0 + ms(1500)) && "not active at began + ends_s");
    assert(!f.update(kLeaper, "A", f.t0 + ms(1500)) && "no block at began + ends_s");
    assert(!f.update(kLeaper, "A", f.t0 + ms(2000)) && "no block after it");

    // The attach at the end dropped the feed: an earlier `now` finds nothing either.
    assert(!f.update(kLeaper, "A", f.t0 + ms(100)) && "the expired feed was dropped, an earlier now is no block");
    assert(!f.feed.active(kLeaper, f.t0 + ms(100)) && "and it is not active");

    // A length that is no number of seconds ends the montage where it began.
    Fixture none;
    none.feed.begin(kLeaper, 7, kLeap, none.t0, 0.0);
    assert(!none.feed.active(kLeaper, none.t0) && "a montage of 0 s is over at once");
}

// 5. after `end`: no block.
void test_end() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    f.feed.begin(kDasher, 3, kDash, f.t0, 1.5);
    assert(f.update(kLeaper, "A", f.t0 + ms(100)) && "a block before end");

    f.feed.end(kLeaper);
    assert(!f.update(kLeaper, "A", f.t0 + ms(200)) && "no block after end");
    assert(!f.feed.active(kLeaper, f.t0 + ms(200)) && "not active after end");
    assert(f.update(kDasher, "A", f.t0 + ms(200)) && "another creature's feed is left alone");

    f.feed.end(kBystander);   // an actor with no feed: nothing happens
    f.feed.end(kLeaper);
    assert(f.feed.active(kDasher, f.t0 + ms(200)) && "end of an unknown actor changes nothing");
}

// 6. a failed export: no block, asked again with the next update, then the reference.
void test_failed_export() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);

    f.sink.fail = true;
    assert(!f.update(kLeaper, "A", f.t0 + ms(100)) && "a failed export is no block at all");
    assert(f.sink.asked.size() == 1 && "the sink was asked once");
    assert(!f.update(kLeaper, "A", f.t0 + ms(200)) && "still failing: still no block");
    assert(f.sink.asked.size() == 2 && "A, never told, was asked again with the next update");

    f.sink.fail = false;
    const auto retried = f.update(kLeaper, "A", f.t0 + ms(300));
    assert(retried && retried->animation && "once it can be exported, the next update carries the reference");
    assert(retried->position == 0.3f && "at that update's own Position");
    assert(f.sink.asked.size() == 3 && "asked once for that update");

    const auto later = f.update(kLeaper, "A", f.t0 + ms(400));
    assert(later && !later->animation && "and the one after carries none");
    assert(f.sink.asked.size() == 3 && "a watcher already told is never asked again");

    // A watcher already told is not asked even while the sink fails.
    f.sink.fail = true;
    const auto told = f.update(kLeaper, "A", f.t0 + ms(500));
    assert(told && !told->animation && "a told watcher still gets its blocks");
    assert(f.sink.asked.size() == 3 && "without a question");
}

// 7. a new use tells every watcher again; the same use again does not, and it moves the clock.
void test_new_use() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    const auto told_a = f.update(kLeaper, "A", f.t0 + ms(100));
    const auto told_b = f.update(kLeaper, "B", f.t0 + ms(100));
    assert(told_a && told_a->animation && told_b && told_b->animation && "both watchers are told the first use");
    assert(f.sink.asked.size() == 2);

    // The same use again: the clock moves, the watchers stay told.
    f.feed.begin(kLeaper, 7, kLeap, f.t0 + ms(500), 1.5);
    const auto same_a = f.update(kLeaper, "A", f.t0 + ms(750));
    assert(same_a && !same_a->animation && "the same use does not tell A again");
    assert(same_a->position == 0.25f && "the clock moved to the new `began`");
    const auto same_b = f.update(kLeaper, "B", f.t0 + ms(750));
    assert(same_b && !same_b->animation && "nor B");
    assert(f.sink.asked.size() == 2 && "no question for the same use");
    assert(f.feed.active(kLeaper, f.t0 + ms(1750)) && "the end moved with the clock (old end was t0 + 1500 ms)");
    assert(!f.feed.active(kLeaper, f.t0 + ms(2000)) && "to the new began + ends_s");

    // A new use: everyone is told again, about the new montage.
    f.feed.begin(kLeaper, 8, kDash, f.t0 + ms(1000), 1.5);
    const auto fresh_a = f.update(kLeaper, "A", f.t0 + ms(1100));
    const auto fresh_b = f.update(kLeaper, "B", f.t0 + ms(1100));
    assert(fresh_a && fresh_a->animation && fresh_b && fresh_b->animation && "a new use tells A and B again");
    assert(f.sink.asked.size() == 4 && "two more questions");
    assert(f.sink.montages[2] == kDash.name && f.sink.montages[3] == kDash.name && "about the new montage");
    assert(fresh_a->position == 0.1f && "from its own start");
    const auto after = f.update(kLeaper, "A", f.t0 + ms(1200));
    assert(after && !after->animation && "and then not again");
}

// 8. `begin` of one creature drops another's expired feed (and keeps one that is still swinging).
void test_begin_drops_expired_feeds() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.0);
    f.feed.begin(kDasher, 3, kDash, f.t0, 3.0);
    assert(f.feed.active(kLeaper, f.t0 + ms(500)) && f.feed.active(kDasher, f.t0 + ms(500)));

    // Never ended, never attached to: the leaper's feed is over by t0 + 2 s, and this begin drops it.
    f.feed.begin(kBystander, 1, kDash, f.t0 + ms(2000), 1.0);
    assert(!f.feed.active(kLeaper, f.t0 + ms(500)) && "X's expired feed is gone: even an earlier now finds none");
    assert(!f.update(kLeaper, "A", f.t0 + ms(500)) && "and attach finds none");
    assert(f.feed.active(kDasher, f.t0 + ms(500)) && "a creature still swinging at that moment keeps its feed");
    assert(f.feed.active(kBystander, f.t0 + ms(2000)) && "and the one that began is active");
}

// 9. the block the feed returns is what write_rep_root_motion encodes: h40 and h41 on the first update only.
void test_the_codec_writes_what_the_feed_returns() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    const auto first = f.update(kLeaper, "A", f.t0 + ms(250));
    const auto later = f.update(kLeaper, "A", f.t0 + ms(250));
    assert(first && later);

    BunchWriter first_bits, later_bits;
    aoc::protocol::emit::write_rep_root_motion(first_bits, *first);
    aoc::protocol::emit::write_rep_root_motion(later_bits, *later);

    // h40 is its SIP and the 128-bit reference, h41 its SIP and one bit: 8 + 128 + 8 + 1 = 145, the span
    // test_rep_root_motion_wire.cpp finds in retail's first update (fixture rm02, bits 369..514).
    BunchWriter sip_40, sip_41;
    sip_40.write_sip(40);
    sip_41.write_sip(41);
    const size_t extra = sip_40.bit_pos() + 128 + sip_41.bit_pos() + 1;
    assert(extra == 145);
    assert(first_bits.bit_pos() == later_bits.bit_pos() + extra && "the first update is h40 + h41 longer");

    // The same bits as a block written out by hand.
    RepRootMotion by_hand;
    by_hand.position = 0.25f;
    by_hand.x = -645801.44;
    by_hand.y = 524344.98;
    by_hand.z = 13747.32;
    by_hand.yaw_deg = 172.5;
    by_hand.vx = -873.8;
    by_hand.vy = 104.4;
    BunchWriter hand_later, hand_first;
    aoc::protocol::emit::write_rep_root_motion(hand_later, by_hand);
    by_hand.animation = FIntrepidNetworkGUID{};
    by_hand.animation->ObjectId = 1001;
    aoc::protocol::emit::write_rep_root_motion(hand_first, by_hand);
    assert(bits_of(later_bits) == bits_of(hand_later) && "a later update is h44, h45, h46, h51");
    assert(bits_of(first_bits) == bits_of(hand_first) && "the first adds h40 and h41 in front");
}

// 10. the same use again, but the old feed's montage is over (its swing never reached `end`): a new swing, not the
// old one's clock moved. A creature's use numbers start again when the creature is made again.
void test_same_use_after_the_montage_is_over() {
    Fixture f;
    f.feed.begin(kLeaper, 7, kLeap, f.t0, 1.5);
    const auto told = f.update(kLeaper, "A", f.t0 + ms(100));
    assert(told && told->animation && "A is told the old swing's montage");
    assert(f.sink.asked.size() == 1);

    // No `end`, no attach until the montage is long over; then use 7 again, for another montage.
    f.feed.begin(kLeaper, 7, kDash, f.t0 + ms(10000), 1.5);
    const auto fresh = f.update(kLeaper, "A", f.t0 + ms(10100));
    assert(fresh && fresh->animation && "A is told again: an over feed is not the new swing's feed");
    assert(f.sink.asked.size() == 2 && "so the sink was asked a second time");
    assert(f.sink.montages[1] == kDash.name && "and about the new montage");
    assert(fresh->position == 0.1f && "Position counts from the new `began`");
}

}  // namespace

int main() {
    test_no_feed_no_block();
    test_first_update_per_watcher();
    test_position_and_pass_through();
    test_the_montage_ends();
    test_end();
    test_failed_export();
    test_new_use();
    test_begin_drops_expired_feeds();
    test_the_codec_writes_what_the_feed_returns();
    test_same_use_after_the_montage_is_over();
    std::printf("NpcRootMotionFeed: all checks pass\n");
    return 0;
}
