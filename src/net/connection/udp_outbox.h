#pragma once
// The game socket's outgoing datagrams, sent by a thread of their own (live, 2026-11-21: with ~212 players one
// `sendto` per datagram, the tunnel's seal and the kernel's UDP path under it were 10-12 % of the combat thread).
//
// `send` copies the datagram into a queue and returns; the outbox's thread takes everything queued at once, seals
// what goes to a tunnel's virtual address (UdpTunnels::seal, the same seal `send_datagram` uses) and sends it with
// one `sendmmsg` per kBatch datagrams (Linux; one `sendto` each elsewhere). The order is the point: one queue, one
// thread, so the datagrams leave in exactly the order `send` was called in, from whichever thread -- each
// connection's packet sequence and its tunnel counter stay in the order they were framed, as with a direct send.
//
// The queue is bounded (kMaxQueued): a sender that finds it full waits for the thread to take it, rather than drop a
// datagram or send around the queue (which would reorder it). Nothing is ever dropped here; a datagram the tunnel
// refuses (stale, oversize) is counted by UdpTunnels as before, a failed send is logged.
//
// `send` reports the datagram as gone out (its length), as a bot's or a stale tunnel's send already is
// (`send_datagram`): a failure is no longer seen by the caller. `stop` sends what is still queued and ends the thread;
// a `send` after it returns false, and the caller sends directly.
// Tests: test_udp_outbox.

#include "net/connection/udp_tunnel.h"
#include "platform/win_sock_compat.h"

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace aoc::net {

class UdpOutbox {
public:
    /// Datagrams per system call.
    static constexpr size_t kBatch = 64;
    /// Several passes' worth of a full server's sends; ~5 MB reserved (address space, touched only as it fills).
    static constexpr size_t kMaxQueued = 4096;

    /// `tunnels` may be null (no tunnel table: every datagram is plaintext). Both outlive the outbox, or its `stop`.
    UdpOutbox(SOCKET sock, UdpTunnels* tunnels);
    ~UdpOutbox();
    UdpOutbox(const UdpOutbox&) = delete;
    UdpOutbox& operator=(const UdpOutbox&) = delete;

    /// Queues `data[0..len)` for `dest`. False once stopped (nothing queued), or for a datagram larger than any the
    /// game sends (kMaxDatagram): the caller sends that one itself, as before.
    bool send(const uint8_t* data, size_t len, const sockaddr_in& dest);
    /// Sends what is queued and joins the thread. Idempotent.
    void stop();

    /// Datagrams the thread has handed to the socket (sent or failed), for the tests.
    uint64_t sent() const;

    /// The tunnel's inner limit: a plaintext game datagram is at most 1028 bytes (ue5::kMaxPacketBytes).
    static constexpr size_t kMaxDatagram = udp_tunnel::kMaxInner;

private:
    struct Datagram {
        Datagram() {}   // `bytes` left unset: `send` writes what it needs, nothing zeroes 1.2 KB per datagram
        sockaddr_in to;
        uint16_t len;
        std::array<uint8_t, kMaxDatagram> bytes;
    };

    void run();
    void send_all(std::vector<Datagram>& out);

    SOCKET sock_;
    UdpTunnels* tunnels_;
    mutable std::mutex mu_;
    std::condition_variable wake_, room_;
    std::vector<Datagram> queued_;   // under mu_; swapped with the thread's own vector, so neither reallocates
    bool idle_ = false;              // the thread waits on `wake_` (under mu_): the next `send` wakes it
    bool stopping_ = false;
    bool stopped_ = false;
    uint64_t sent_ = 0;              // under mu_
    uint64_t failures_ = 0;          // the thread's own: failed sends, for the log's rate
    std::thread thread_;
};

}  // namespace aoc::net
