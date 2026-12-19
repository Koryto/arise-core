// Proof for aoc::net::InboundQueue (net/connection/inbound_queue.h): the game socket's datagrams from the receive
// thread to the combat thread, in order, bytes and source exact, newest dropped at each cap, and a wait that returns on
// a push from the other thread.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/connection/inbound_queue.h"
#include "features/anticheat/data/move_gate.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

namespace {

sockaddr_in address(uint32_t ip, uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_addr.s_addr = htonl(ip);
    out.sin_port = htons(port);
    return out;
}

}  // namespace

int main() {
    using aoc::net::InboundQueue;

    // In arrival order, each with its own bytes and source.
    {
        InboundQueue queue;
        const std::vector<uint8_t> first{0x01, 0x02, 0x03}, second{0xff};
        assert(queue.push(first.data(), first.size(), address(0x7f000001, 7777), false));
        assert(queue.push(second.data(), second.size(), address(0xf0000005, 17777), true));
        auto taken = queue.take_all();
        assert(taken.size() == 2);
        assert(taken[0].bytes == first && !taken[0].handshake);
        assert(ntohl(taken[0].from.sin_addr.s_addr) == 0x7f000001 && ntohs(taken[0].from.sin_port) == 7777);
        assert(taken[1].bytes == second && taken[1].handshake);
        assert(ntohl(taken[1].from.sin_addr.s_addr) == 0xf0000005 && ntohs(taken[1].from.sin_port) == 17777);
        assert(queue.take_all().empty());
        assert(queue.dropped() == 0);
        std::cout << "  [ok] datagrams come out in order, bytes and source exact, and the queue is empty after\n";
    }

    // Each datagram carries the time it was queued: its arrival, not the time the combat thread takes it (docs/anticheat.md "Movement": a stall of the
    // combat loop must not read as the clients' clocks running fast).
    {
        InboundQueue queue;
        const std::vector<uint8_t> one{0x01};
        const auto before = std::chrono::steady_clock::now();
        assert(queue.push(one.data(), one.size(), address(0x7f000001, 1), false));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        assert(queue.push(one.data(), one.size(), address(0x7f000001, 1), false));
        const auto later = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));   // the "stall": taken after
        const auto taken = queue.take_all();
        assert(taken.size() == 2 && taken[0].received >= before && taken[0].received < taken[1].received && taken[1].received <= later);
        std::cout << "  [ok] each datagram is stamped with its arrival, not its handling\n";
    }

    // Each cap drops the newest and counts it; taking everything frees the caps again.
    {
        InboundQueue queue(InboundQueue::Limits{3, 10, 1});
        const std::vector<uint8_t> four(4, 0xaa);
        const auto from = address(0x0a000001, 1);
        assert(queue.push(four.data(), four.size(), from, true));
        assert(!queue.push(four.data(), four.size(), from, true));   // the handshake cap (1)
        assert(queue.push(four.data(), four.size(), from, false));
        assert(!queue.push(four.data(), four.size(), from, false));  // the byte cap: 4 + 4 + 4 > 10
        assert(queue.push(four.data(), 2, from, false));             // 10 bytes exactly
        assert(!queue.push(four.data(), 0, from, false));            // the entry cap (3)
        assert(queue.dropped() == 3);
        assert(queue.take_all().size() == 3);
        assert(queue.push(four.data(), four.size(), from, true));    // all three caps free again
        assert(queue.dropped() == 3);
        std::cout << "  [ok] the entry, byte and handshake caps each drop the newest, counted\n";
    }

    // A handler can stall after taking batch A while batch B fills and loses the newest moves. B still precedes that
    // loss: its drop snapshot must be consumed after B, so the next batch C reanchors on the missing path, not before it.
    {
        using aoc::anticheat::MoveGate;
        using Finding = MoveGate::Finding;
        InboundQueue queue(InboundQueue::Limits{2, 16, 2});
        const uint8_t byte = 1;
        const auto from = address(0x7f000001, 1);
        assert(queue.push(&byte, 1, from, false));
        uint64_t dropped = 99;
        const auto a = queue.take_all(&dropped);
        assert(a.size() == 1 && dropped == 0);

        // While A is handled, B fills and newer datagrams are lost. Reading dropped() now would advance too early.
        assert(queue.push(&byte, 1, from, false));
        assert(queue.push(&byte, 1, from, false));
        assert(!queue.push(&byte, 1, from, false));
        assert(dropped == 0 && queue.dropped() == 1);
        const auto b = queue.take_all(&dropped);
        assert(b.size() == 2 && dropped == 1);
        assert(queue.push(&byte, 1, from, false));   // C arrives after the lost moves

        MoveGate before;
        MoveGate::Config config;
        before.reanchor({0, 0, 0}, 100, 100);
        assert(before.feed(config, {75, 0, 0}, 1, 100.1, 100.1) == Finding::None);
        // B's last move at t=100.1; C's first at t=122.1. A normal 750 cm/s walk exceeds the 10 s budget.
        const std::array<double, 3> after_gap{75 + 750 * 22, 0, 0};
        auto premature = before;
        assert(premature.feed(config, after_gap, 1, 122.1, 122.1) == Finding::Speed);
        const double previous_round_started = 100, this_round_started = 122;
        assert(aoc::anticheat::drops_hide_a_path(dropped != 0, this_round_started - previous_round_started));
        before.reanchor(after_gap, 122.1, 122.1);   // the epoch changes after B, before C
        assert(before.feed(config, {after_gap[0] + 75, 0, 0}, 1, 122.2, 122.2) == Finding::None);
        uint64_t next_dropped = 99;
        assert(queue.take_all(&next_dropped).size() == 1 && next_dropped == dropped);
        assert(!aoc::anticheat::drops_hide_a_path(true, 0.016));   // on-time floods still do not reanchor
        std::cout << "  [ok] losses while a batch is handled belong to the next batch's snapshot\n";
    }

    // The wait: at its deadline when nothing comes, at once when something is queued, and early on another thread's
    // push. Bounds are loose on purpose: a loaded CI runner stretches every sleep (docs: flaky tests = real clock).
    {
        InboundQueue queue;
        const auto start = InboundQueue::Clock::now();
        assert(!queue.wait_until(start + std::chrono::milliseconds(50)));
        assert(InboundQueue::Clock::now() - start >= std::chrono::milliseconds(50));

        const uint8_t byte = 0x42;
        std::thread producer([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            queue.push(&byte, 1, address(0x7f000001, 2), false);
        });
        const auto waited_from = InboundQueue::Clock::now();
        assert(queue.wait_until(waited_from + std::chrono::seconds(5)));
        assert(InboundQueue::Clock::now() - waited_from < std::chrono::seconds(4));
        producer.join();
        assert(queue.wait_until(InboundQueue::Clock::now() + std::chrono::seconds(5)));  // already queued, before expiry
        // A queued datagram cannot extend the rest between combat passes after its deadline. Leave it queued
        // for the next pass rather than repeatedly draining fresh input and starving the combat tick.
        const auto expired = InboundQueue::Clock::now() - std::chrono::seconds(1);
        assert(!queue.wait_until(expired));
        const auto retained = queue.take_all();
        assert(retained.size() == 1 && retained.front().bytes == std::vector<uint8_t>{byte});
        std::cout << "  [ok] wait_until returns at its deadline, on another thread's push, and at once when queued\n";
    }

    std::cout << "test_inbound_queue: ok\n";
    return 0;
}
