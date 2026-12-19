// The game socket's outbox (net/connection/udp_outbox.h) over real UDP sockets on 127.0.0.1:
//  - four threads sending at once, each to its own receiver, more than the queue holds: every receiver sees its own
//    datagrams in the order they were sent (a sender that went around a full queue, or a second sending thread,
//    would reorder them), and the outbox hands every one to the socket;
//  - a tunnel's datagrams are sealed on the outbox's thread in queue order: the launcher opens each with the s2c key,
//    the tunnel counter rising one by one with the payloads;
//  - `stop` sends what is still queued; a `send` after it, or of a datagram larger than the game sends, is refused
//    (the caller sends it itself);
//  - the cost on the calling thread, a direct `send_datagram` against `UdpOutbox::send`, printed (not asserted).
#undef NDEBUG
#include "net/connection/tunnel_io.h"
#include "net/connection/udp_outbox.h"
#include "net/connection/udp_tunnel.h"
#include "platform/win_sock_compat.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace {

using aoc::net::UdpOutbox;
using aoc::net::UdpTunnels;
namespace tunnel = aoc::net::udp_tunnel;
using Bytes = std::vector<uint8_t>;

#ifdef _WIN32
using sock_len = int;
#else
using sock_len = socklen_t;
#endif

// A loopback UDP socket on an ephemeral port, with as large a receive buffer as the system allows.
struct Socket {
    SOCKET fd;
    sockaddr_in addr{};
    Socket() {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        assert(fd != INVALID_SOCKET);
        const int rcvbuf = 8 << 20;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        assert(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        sock_len length = sizeof(addr);
        assert(::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &length) == 0);
    }
    Socket(const Socket&) = delete;
    ~Socket() { ::closesocket(fd); }
    std::optional<Bytes> receive(int ms) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval timeout{ms / 1000, (ms % 1000) * 1000};
        if (::select(static_cast<int>(fd) + 1, &set, nullptr, nullptr, &timeout) <= 0) return std::nullopt;
        uint8_t buf[2048];
        const int n = static_cast<int>(::recv(fd, reinterpret_cast<char*>(buf), sizeof(buf), 0));
        if (n < 0) return std::nullopt;
        return Bytes(buf, buf + n);
    }
};

// A datagram of 60-1000 bytes whose first four carry `seq`.
Bytes numbered(uint32_t seq) {
    Bytes datagram(60 + (seq * 37) % 940, static_cast<uint8_t>(seq));
    std::memcpy(datagram.data(), &seq, sizeof(seq));
    return datagram;
}
uint32_t number_of(const Bytes& datagram) {
    uint32_t seq = 0;
    std::memcpy(&seq, datagram.data(), sizeof(seq));
    return seq;
}

}  // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    {   // order per destination, with four senders at once and more queued than the queue holds
        constexpr size_t kSenders = 4;
        constexpr uint32_t kEach = 3000;   // 12 000 in all: the queue (4096) fills, and senders wait for room
        Socket server;
        std::vector<std::unique_ptr<Socket>> receivers;
        for (size_t i = 0; i < kSenders; ++i) receivers.push_back(std::make_unique<Socket>());
        UdpOutbox outbox(server.fd, nullptr);

        std::vector<std::vector<uint32_t>> seen(kSenders);
        std::vector<std::thread> readers;
        for (size_t i = 0; i < kSenders; ++i)
            readers.emplace_back([&, i] {
                while (const auto datagram = receivers[i]->receive(1000)) seen[i].push_back(number_of(*datagram));
            });
        std::vector<std::thread> senders;
        for (size_t i = 0; i < kSenders; ++i)
            senders.emplace_back([&, i] {
                for (uint32_t seq = 0; seq < kEach; ++seq) {
                    const Bytes datagram = numbered(seq);
                    assert(outbox.send(datagram.data(), datagram.size(), receivers[i]->addr));
                }
            });
        for (auto& sender : senders) sender.join();
        outbox.stop();
        for (auto& reader : readers) reader.join();
        assert(outbox.sent() == kSenders * kEach);
        size_t received = 0;
        for (size_t i = 0; i < kSenders; ++i) {
            for (size_t k = 1; k < seen[i].size(); ++k) assert(seen[i][k] > seen[i][k - 1]);   // never out of order
            received += seen[i].size();
        }
        assert(received > 0);
        std::cout << "  [ok] " << kSenders << " senders x " << kEach << ": every destination in send order ("
                  << received << " of " << kSenders * kEach << " read back on loopback)\n";
    }

    {   // a tunnel's datagrams: sealed in queue order, the counter rising with them
        Socket server, launcher_socket;
        UdpTunnels tunnels(8, 1);
        const auto opened = tunnels.open("outbox-test");
        assert(opened);
        const auto keys = tunnel::derive_keys(opened->secret.data(), opened->conn_id);
        {   // the launcher's keepalive tells the table where it is
            Bytes hello(tunnel::kOverhead);
            assert(tunnel::seal_packet(hello.data(), 0, keys.c2s, opened->conn_id, 1) == hello.size());
            assert(!tunnels.open_in_place(hello.data(), hello.size(), launcher_socket.addr));
        }
        UdpOutbox outbox(server.fd, &tunnels);
        constexpr uint32_t kCount = 500;
        for (uint32_t seq = 0; seq < kCount; ++seq) {
            const Bytes datagram = numbered(seq);
            assert(outbox.send(datagram.data(), datagram.size(), opened->virtual_addr));
        }
        outbox.stop();
        uint64_t last_counter = 0;
        uint32_t opened_count = 0;
        while (auto datagram = launcher_socket.receive(300)) {
            uint64_t conn_id = 0, counter = 0;
            assert(tunnel::parse_header(datagram->data(), datagram->size(), conn_id, counter) && conn_id == opened->conn_id);
            const long n = tunnel::open_packet(datagram->data(), datagram->size(), keys.s2c, counter);
            assert(n > 0);
            const Bytes inner(datagram->begin() + tunnel::kHeaderSize, datagram->begin() + tunnel::kHeaderSize + n);
            assert(inner == numbered(number_of(inner)));       // the bytes as queued
            assert(counter > last_counter);                    // sealed in queue order ...
            assert(number_of(inner) + 1 == counter);           // ... one counter per datagram, the first is 1
            last_counter = counter;
            ++opened_count;
        }
        assert(opened_count > 0 && outbox.sent() == kCount);
        std::cout << "  [ok] a tunnel's datagrams are sealed on the outbox's thread in queue order (" << opened_count
                  << " of " << kCount << " opened by the launcher)\n";
    }

    {   // stop, and what is refused
        Socket server, receiver;
        UdpOutbox outbox(server.fd, nullptr);
        const Bytes big(UdpOutbox::kMaxDatagram + 1, 0);
        assert(!outbox.send(big.data(), big.size(), receiver.addr));
        const Bytes last = numbered(7);
        assert(outbox.send(last.data(), last.size(), receiver.addr));
        outbox.stop();
        assert(outbox.sent() == 1);
        assert(!outbox.send(last.data(), last.size(), receiver.addr));
        const auto datagram = receiver.receive(300);
        assert(datagram && *datagram == last);
        outbox.stop();   // twice is nothing
        std::cout << "  [ok] stop sends what is queued; after it, and past the largest datagram, the caller sends\n";
    }

    {   // the calling thread's cost per datagram (the combat thread's, in the server): bursts of 1000, a pass's worth
        Socket server, receiver;
        constexpr int kBursts = 20, kBurst = 1000;
        const Bytes datagram = numbered(400);
        using Clock = std::chrono::steady_clock;
        Clock::duration direct{}, queued{};
        for (int b = 0; b < kBursts; ++b) {
            const auto t0 = Clock::now();
            for (int i = 0; i < kBurst; ++i)
                aoc::net::send_datagram(nullptr, server.fd, datagram.data(), datagram.size(), receiver.addr);
            direct += Clock::now() - t0;
            while (receiver.receive(0)) {}
        }
        UdpOutbox outbox(server.fd, nullptr);
        for (int b = 0; b < kBursts; ++b) {
            const auto t0 = Clock::now();
            for (int i = 0; i < kBurst; ++i) outbox.send(datagram.data(), datagram.size(), receiver.addr);
            queued += Clock::now() - t0;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));   // the rest of the tick: the outbox sends
            while (receiver.receive(0)) {}
        }
        outbox.stop();
        const auto per = [&](Clock::duration d) {
            return std::chrono::duration<double, std::micro>(d).count() / (kBursts * kBurst);
        };
        std::cout << "  [info] " << datagram.size() << "-byte datagrams in bursts of " << kBurst
                  << ", the caller's cost each: direct sendto " << per(direct) << " us, outbox send " << per(queued)
                  << " us\n";
    }

    std::cout << "test_udp_outbox: all passed\n";
    return 0;
}
