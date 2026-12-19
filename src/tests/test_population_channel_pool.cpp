// A population channel index is opened again only once the client has
// acknowledged everything sent on it, the close included
// (net/npc/population_channels.h) -- and why that, and not a bare resend of
// the close, is what keeps the next monster on the index visible.
#include "net/connection/reliable_resend.h"
#include "net/npc/population_channels.h"
#include "tests/source_pins.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <map>
#include <optional>
#include <set>
#include <vector>

using aoc::net::kPopulationChannelCapacity;
using aoc::net::kPopulationFirstChannel;
using aoc::net::PopulationChannelPool;
using aoc::net::ReliableFragment;
using aoc::net::ReliableResend;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static ReliableFragment bunch_on(uint32_t channel) {
    const uint8_t bits[2] = {0x5A, 0x01};
    return ReliableFragment::of(channel, bits, 9);
}

// The record's word on a packet: delivered (history bit set) or lost.
static std::vector<uint32_t> all_delivered() { return {0xFFFFFFFFu}; }
static std::vector<uint32_t> newest_lost() { return {0xFFFFFFFEu}; }

static void an_index_is_not_handed_out_while_its_close_is_unacknowledged() {
    PopulationChannelPool pool;
    ReliableResend record;
    const uint32_t first = pool.acquire(1);
    CHECK(first == kPopulationFirstChannel);
    CHECK(pool.acquire(1) == first);          // the actor keeps what it has
    CHECK(pool.channel_of(1) == first);
    record.sent(10, bunch_on(first));         // the open
    CHECK(record.lost(9, 10, all_delivered()).empty());
    record.sent(11, bunch_on(first));         // the close
    pool.release(1);
    CHECK(pool.channel_of(1) == 0);
    CHECK(pool.is_closing(1));
    CHECK(pool.closing() == 1);

    // The close not yet acknowledged: the index stays out, the next actor
    // gets a fresh one, and actor 1 itself cannot open again.
    CHECK(pool.reclaim(record) == 0);
    CHECK(pool.acquire(2) == first + 1);
    CHECK(pool.acquire(1) == 0);
    CHECK(pool.is_closing(1));

    // Acknowledged: back in the pool, and actor 1 free to open again.
    CHECK(record.lost(10, 11, all_delivered()).empty());
    CHECK(pool.reclaim(record) == 1);
    CHECK(!pool.is_closing(1));
    CHECK(pool.closing() == 0);
    CHECK(pool.acquire(3) == first);
    CHECK(pool.acquire(1) == first + 2);
}

static void a_close_being_resent_keeps_its_index_out() {
    PopulationChannelPool pool;
    ReliableResend record;
    const uint32_t channel = pool.acquire(7);
    record.sent(20, bunch_on(channel));       // the close
    pool.release(7);
    // Reported lost, handed back and sent again under packet 21.
    auto back = record.lost(19, 20, newest_lost());
    CHECK(back.size() == 1);
    for (auto& fragment : back) record.sent(21, std::move(fragment));
    CHECK(pool.reclaim(record) == 0);
    CHECK(pool.is_closing(7));
    CHECK(record.lost(20, 21, all_delivered()).empty());
    CHECK(pool.reclaim(record) == 1);
}

static void an_index_the_record_forgot_is_retired() {
    PopulationChannelPool pool;
    ReliableResend record(1);
    const uint32_t a = pool.acquire(1);
    const uint32_t b = pool.acquire(2);
    record.sent(1, bunch_on(a));              // a's close...
    pool.release(1);
    record.sent(2, bunch_on(b));              // ...forgotten by the bound here
    CHECK(record.ever_forgotten(a));
    CHECK(record.pending_on(a) == 0);         // nothing waiting, yet not settled
    CHECK(pool.reclaim(record) == 0);
    CHECK(pool.retired() == 1);
    CHECK(pool.closing() == 0);
    CHECK(!pool.is_closing(1));
    // Never handed out again.
    for (uint64_t actor = 10; actor < 20; ++actor) CHECK(pool.acquire(actor) != a);
    // And its actor is stranded, not released: whether the client ever had
    // the close is not known, so it may still be bound to the old channel.
    CHECK(pool.is_stranded(1));
    CHECK(!pool.may_open(1));
    CHECK(pool.acquire(1) == 0);
    CHECK(pool.stranded() == 1);

    // A close that never went out: the client still has the channel open,
    // with the actor on it.
    PopulationChannelPool dropped;
    const uint32_t c = dropped.acquire(5);
    dropped.abandon(5);
    CHECK(dropped.retired() == 1);
    CHECK(dropped.channel_of(5) == 0);
    CHECK(!dropped.is_closing(5));
    CHECK(dropped.is_stranded(5));
    CHECK(dropped.acquire(5) == 0);
    CHECK(dropped.acquire(6) == c + 1);
    dropped.clear();
    CHECK(!dropped.is_stranded(5) && dropped.stranded() == 0);
    CHECK(dropped.acquire(5) == kPopulationFirstChannel);
}

// A report too far ahead forgets the close while it is still in flight: the
// index is retired at once, and the actor stays stranded after the record
// has nothing of the index left -- the close may be queued behind a gap on
// the client that nothing fills.
static void a_close_forgotten_in_flight_strands_its_actor() {
    PopulationChannelPool pool;
    ReliableResend record;
    const uint32_t a = pool.acquire(1);
    record.sent(60, bunch_on(a));             // the close
    pool.release(1);
    CHECK(record.lost(59, static_cast<uint16_t>(59 + ReliableResend::kLongestReport + 1),
                      std::vector<uint32_t>(8, 0xFFFFFFFFu)).empty());
    CHECK(record.ever_forgotten(a));
    CHECK(pool.reclaim(record) == 0);
    CHECK(pool.retired() == 1 && pool.closing() == 0);
    CHECK(pool.is_stranded(1) && !pool.may_open(1));
    CHECK(pool.reclaim(record) == 0);
    CHECK(pool.acquire(1) == 0);
    CHECK(pool.acquire(2) == a + 1);
}

static void the_range_runs_out_and_a_new_connection_starts_again() {
    PopulationChannelPool pool;
    for (uint64_t actor = 0; actor < kPopulationChannelCapacity; ++actor)
        CHECK(pool.acquire(actor + 1) != 0);
    CHECK(pool.open() == kPopulationChannelCapacity);
    CHECK(pool.acquire(kPopulationChannelCapacity + 1) == 0);
    pool.release(1);
    // Closing is not free.
    CHECK(pool.acquire(kPopulationChannelCapacity + 1) == 0);
    ReliableResend record;   // nothing held: the close was acknowledged
    CHECK(pool.reclaim(record) == 1);
    CHECK(pool.acquire(kPopulationChannelCapacity + 1) == kPopulationFirstChannel);
    pool.clear();
    CHECK(pool.open() == 0 && pool.closing() == 0 && pool.retired() == 0);
    CHECK(pool.acquire(99) == kPopulationFirstChannel);
}

// ---------------------------------------------------------------------------
// The client, as far as it decides this: the rules read out of
// game client (CL439850) -- docs/open-defects.md, "A lost
// packet stalled a channel", and PopulationChannelPool.
//
//  * a reliable bunch at or below InReliable[ch] is dropped;
//  * one past InReliable[ch] + 1 is queued on the channel, a channel being
//    made for it from its name if there is none -- and a close has no name,
//    so a close finding no channel drops the connection;
//  * a close processed in order deletes the channel and its queue, and
//    leaves InReliable where it is.
struct ClientModel {
    enum class Kind { Open, Close };
    struct Bunch {
        uint32_t channel = 0;
        uint16_t sequence = 0;
        Kind kind = Kind::Open;
        uint64_t actor = 0;
    };
    struct Channel {
        uint64_t actor = 0;
        std::map<uint16_t, Bunch> queued;
    };
    std::map<uint32_t, uint16_t> in_reliable;
    std::map<uint32_t, Channel> channels;
    std::set<uint64_t> shown;
    bool disconnected = false;

    void receive(const Bunch& bunch) {
        auto [last, fresh] = in_reliable.try_emplace(bunch.channel, uint16_t{953});
        if (bunch.sequence <= last->second) return;   // a duplicate, or outdated
        auto channel = channels.find(bunch.channel);
        if (channel == channels.end()) {
            if (bunch.kind == Kind::Close) { disconnected = true; return; }
            channel = channels.emplace(bunch.channel, Channel{}).first;
        }
        if (bunch.sequence != last->second + 1) {
            channel->second.queued[bunch.sequence] = bunch;   // and acknowledged
            return;
        }
        process(bunch);
        // What was waiting on this one, while the channel lasts.
        for (;;) {
            channel = channels.find(bunch.channel);
            if (channel == channels.end()) break;
            const auto next = channel->second.queued.find(static_cast<uint16_t>(last->second + 1));
            if (next == channel->second.queued.end()) break;
            const Bunch waiting = next->second;
            channel->second.queued.erase(next);
            process(waiting);
        }
    }

private:
    void process(const Bunch& bunch) {
        in_reliable[bunch.channel] = bunch.sequence;
        auto& channel = channels[bunch.channel];
        if (bunch.kind == Kind::Open) {
            channel.actor = bunch.actor;
            shown.insert(bunch.actor);
        } else {
            shown.erase(channel.actor);
            channels.erase(bunch.channel);   // UChannel::CleanUp: the queue goes with it
        }
    }
};

// The server side of the same exchange: a sequence tracker per channel that
// survives the channel, as `last_outgoing_reliable_chseq` does, a packet
// sequence, the record, and a wire that can lose a packet.
struct Session {
    ClientModel client;
    ReliableResend record;
    std::map<uint32_t, uint16_t> tracker;
    std::map<uint16_t, ClientModel::Bunch> in_packet;   // what each packet carried
    std::set<uint16_t> kept;                             // the packets the record holds
    uint16_t out_seq = 100;
    uint16_t acked = 99;
    std::set<uint16_t> dropped;

    uint16_t send(uint32_t channel, ClientModel::Kind kind, uint64_t actor, bool keep, bool lose = false) {
        auto [last, fresh] = tracker.try_emplace(channel, uint16_t{953});
        const ClientModel::Bunch bunch{channel, ++last->second, kind, actor};
        const uint16_t packet = out_seq++;
        in_packet[packet] = bunch;
        if (keep) { record.sent(packet, bunch_on(channel)); kept.insert(packet); }
        if (lose) dropped.insert(packet);
        else client.receive(bunch);
        return packet;
    }
    // The client's next report, covering everything sent so far; what it
    // reports lost is sent again, under the sequence it had.
    void report() {
        const uint16_t newest = static_cast<uint16_t>(out_seq - 1);
        std::vector<uint32_t> history(8, 0xFFFFFFFFu);
        for (const auto packet : dropped) {
            const auto index = static_cast<size_t>(ReliableResend::difference(newest, packet));
            history[index / 32] &= ~(1u << (index % 32));
        }
        std::vector<uint16_t> lost_packets;
        for (uint16_t packet = static_cast<uint16_t>(acked + 1); packet != out_seq; ++packet)
            if (dropped.count(packet) && kept.count(packet)) lost_packets.push_back(packet);
        const auto back = record.lost(acked, newest, history);
        acked = newest;
        dropped.clear();
        // The record hands back bits; the model needs the bunch the bits
        // were, which is the one its lost packet carried.
        size_t index = 0;
        for (const auto& fragment : back) {
            if (index >= lost_packets.size()) break;
            const auto bunch = in_packet[lost_packets[index++]];
            const uint16_t packet = out_seq++;
            in_packet[packet] = bunch;
            record.sent(packet, fragment);
            kept.insert(packet);
            client.receive(bunch);
        }
    }
};

// Before 2026-09-22: the close is not kept, the index goes straight back, and
// the next monster opens on it in the same tick. The close's packet is lost.
static void as_it_was_the_next_monster_waits_behind_the_lost_close() {
    Session s;
    const uint32_t ch = kPopulationFirstChannel;
    s.send(ch, ClientModel::Kind::Open, 1, true);
    s.send(ch, ClientModel::Kind::Close, 1, false, /*lose=*/true);
    s.send(ch, ClientModel::Kind::Open, 2, true);
    s.report();
    CHECK(s.client.shown.count(1));    // the old monster stands
    CHECK(!s.client.shown.count(2));   // the new one is queued, for good
    CHECK(s.client.channels[ch].queued.size() == 1);
}

// The close kept and resent, the index still handed straight back: the
// resent close lands in order and frees the reopen queued behind it, which
// the client had acknowledged and nobody sends again. The new monster's own
// close then finds no channel.
static void a_bare_resend_destroys_the_queued_reopen() {
    Session s;
    const uint32_t ch = kPopulationFirstChannel;
    s.send(ch, ClientModel::Kind::Open, 1, true);
    s.send(ch, ClientModel::Kind::Close, 1, true, /*lose=*/true);
    s.send(ch, ClientModel::Kind::Open, 2, true);
    s.report();
    CHECK(!s.client.shown.count(1));
    CHECK(!s.client.shown.count(2));   // freed unread with the channel
    CHECK(!s.client.disconnected);
    s.send(ch, ClientModel::Kind::Close, 2, true);
    CHECK(s.client.disconnected);      // "unknown channel type", ConnectionLost
}

// The pool: the closing index stays out until the close is acknowledged, the
// next monster takes another, the lost close is sent again and lands, and
// only then does the index open again -- visibly.
static void with_the_pool_every_monster_is_shown() {
    Session s;
    PopulationChannelPool pool;
    const uint32_t a = pool.acquire(1);
    s.send(a, ClientModel::Kind::Open, 1, true);
    s.report();
    s.send(a, ClientModel::Kind::Close, 1, true, /*lose=*/true);
    pool.release(1);
    // The same tick opens the next monster.
    pool.reclaim(s.record);
    const uint32_t b = pool.acquire(2);
    CHECK(b != a);
    s.send(b, ClientModel::Kind::Open, 2, true);
    CHECK(s.client.shown.count(2));
    CHECK(pool.acquire(1) == 0);       // not while its old index is closing
    // The report: the close went missing, and goes again.
    s.report();
    CHECK(!s.client.shown.count(1));
    CHECK(s.client.channels.count(a) == 0);
    // Its resend is not acknowledged yet: still out.
    CHECK(pool.reclaim(s.record) == 0);
    s.report();
    CHECK(pool.reclaim(s.record) == 1);
    // The index opens again, its sequence continuing, and is taken.
    const uint32_t again = pool.acquire(3);
    CHECK(again == a);
    s.send(again, ClientModel::Kind::Open, 3, true);
    CHECK(s.client.shown.count(3));
    s.send(again, ClientModel::Kind::Close, 3, true);
    CHECK(!s.client.shown.count(3));
    CHECK(!s.client.disconnected);
    CHECK(s.client.shown.count(2));
}

// #1747: a foliage cell's reopen bunch forgotten by the bound: its channel is retired and the cell opens again on a new index.
static void a_forgotten_foliage_bunch_retires_the_channel_and_the_cell_opens_again() {
    PopulationChannelPool pool;
    ReliableResend record(1);
    const uint32_t cell = pool.acquire(7);
    const uint32_t other = pool.acquire(8);
    record.sent(1, bunch_on(cell));          // the reopen of cell 7 ...
    record.sent(2, bunch_on(other));         // ... forgotten by the bound here
    CHECK(record.ever_forgotten(cell));
    CHECK(pool.retire_if_forgotten(7, record) == cell);
    CHECK(pool.retired() == 0);   // monsters' counter, not this
    CHECK(pool.channel_of(7) == 0);
    CHECK(!pool.is_stranded(7));             // not stranded: the cell asks again
    const uint32_t again = pool.acquire(7);
    CHECK(again != 0 && again != cell && again != other);
    CHECK(!record.ever_forgotten(again));
    CHECK(pool.retire_if_forgotten(7, record) == 0);   // the new index forgot nothing
    CHECK(pool.channel_of(7) == again);
}

static void a_channel_that_forgot_nothing_is_kept() {
    PopulationChannelPool pool;
    ReliableResend record;
    const uint32_t cell = pool.acquire(7);
    record.sent(1, bunch_on(cell));
    CHECK(pool.retire_if_forgotten(7, record) == 0);
    CHECK(pool.channel_of(7) == cell);
    CHECK(pool.retire_if_forgotten(99, record) == 0);
    CHECK(pool.retired() == 0);
}

static void the_tick_recovers_before_it_asks_and_spares_a_closing_actor() {
    const auto src = source_pins::without_comments(
        source_pins::read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/foliage_cells.inl"));
    const auto recover = src.find("recover_forgotten_foliage_views(cs, client_key);");
    const auto ask = src.find("const auto ask = [&]");
    CHECK(recover != std::string::npos && ask != std::string::npos && recover < ask);
    // An actor owing its Destroyed close is left to retire_node_foliage_views; a cell is recovered once a connection.
    const auto fn = src.find("void recover_forgotten_foliage_views(");
    CHECK(fn != std::string::npos);
    const auto guard = src.find("node_foliage_retiring_.count(actor) || cs.foliage_recovered.count(actor)", fn);
    const auto retire = src.find("retire_if_forgotten(actor, cs.reliable_resend)", fn);
    CHECK(guard != std::string::npos && retire != std::string::npos && guard < retire);
    CHECK(src.find("cs.foliage_recovered.insert(actor)", fn) != std::string::npos);
}

int main() {
    an_index_is_not_handed_out_while_its_close_is_unacknowledged();
    a_close_being_resent_keeps_its_index_out();
    an_index_the_record_forgot_is_retired();
    a_close_forgotten_in_flight_strands_its_actor();
    the_range_runs_out_and_a_new_connection_starts_again();
    as_it_was_the_next_monster_waits_behind_the_lost_close();
    a_bare_resend_destroys_the_queued_reopen();
    with_the_pool_every_monster_is_shown();
    a_forgotten_foliage_bunch_retires_the_channel_and_the_cell_opens_again();
    a_channel_that_forgot_nothing_is_kept();
    the_tick_recovers_before_it_asks_and_spares_a_closing_actor();
    if (failures) { std::printf("%d failure(s)\n", failures); return EXIT_FAILURE; }
    std::printf("ALL PASSED\n");
    return EXIT_SUCCESS;
}
