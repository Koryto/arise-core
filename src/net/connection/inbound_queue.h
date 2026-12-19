#pragma once
// The game socket's datagrams, from the thread that reads the socket to the combat thread that handles them
// (docs/net-lock-inventory.md, "Inbound queue").
//
// Until 2026-11 the receive thread handled every datagram itself (`GameServer::run_loop` -> `handle_packet`), taking
// `client_mu_` several times per datagram while the combat pass held it nearly throughout. Live, with 40-67 players,
// it waited for that lock ~89 % of the time, and the kernel dropped 6-40 % of the clients' datagrams on the full
// socket buffer (/proc/net/snmp RcvbufErrors). Now the receive thread only reads, decrypts and pushes here; the
// combat thread takes everything queued in its rest between passes (`GameServer::drain_inbound_until`), so one thread
// handles the datagrams and the world, and no lock passes between them per datagram.
//
// One producer and one consumer, a mutex held for a push or a swap only. Full means newest dropped, as the kernel
// does: an entry cap, a byte cap, and a cap of its own for handshake datagrams, so that a handshake flood cannot fill
// the queue before HandshakeService's per-source limiter ever sees it.
#include "platform/win_sock_compat.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace aoc::net {

struct InboundDatagram {
    std::vector<uint8_t> bytes;   // the datagram as handle_packet reads it: a tunnel's inner datagram, decrypted
    sockaddr_in from{};           // its source: a tunnel's virtual 240.0.x.y address
    bool handshake = false;
    /// When the receive thread queued it: the time the datagram ARRIVED, whatever the combat thread was doing. The anti-cheat's clock check
    /// is held to this, not to the time the datagram is handled (docs/anticheat.md "Movement", 2026-11-17: a 22 s stall of the combat loop
    /// is not the client's clock running fast).
    std::chrono::steady_clock::time_point received{};
};

class InboundQueue {
public:
    using Clock = std::chrono::steady_clock;

    struct Limits {
        // About 1.2 s of the live rate (1 700 datagrams/s at 67 players): a pass that runs long is caught up, a
        // stalled consumer is not hidden behind seconds of stale input.
        size_t entries = 2048;
        size_t bytes = 4u << 20;   // 2 048 x the client's 1 028-byte MaxPacket, twice over
        size_t handshakes = 256;
    };

    explicit InboundQueue(Limits limits) : limits_(limits) {}
    InboundQueue() : InboundQueue(Limits{}) {}

    /// Queues a copy of `data`; false (and counted in `dropped`) when a cap is reached.
    bool push(const uint8_t* data, size_t len, const sockaddr_in& from, bool handshake) {
        bool was_empty = false;
        const auto received = Clock::now();
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (queue_.size() >= limits_.entries || bytes_ + len > limits_.bytes ||
                (handshake && handshakes_ >= limits_.handshakes)) {
                ++dropped_;
                return false;
            }
            was_empty = queue_.empty();
            queue_.push_back(InboundDatagram{std::vector<uint8_t>(data, data + len), from, handshake, received});
            bytes_ += len;
            if (handshake) ++handshakes_;
        }
        if (was_empty) ready_.notify_one();
        return true;
    }

    /// Everything queued, in arrival order, and the queue empty again. Optionally snapshots losses before this take,
    /// under the same lock: losses while the caller handles this batch belong to the next batch's missing path.
    std::deque<InboundDatagram> take_all(uint64_t* dropped = nullptr) {
        std::deque<InboundDatagram> out;
        std::lock_guard<std::mutex> lock(mu_);
        if (dropped) *dropped = dropped_;
        out.swap(queue_);
        bytes_ = 0;
        handshakes_ = 0;
        return out;
    }

    /// Waits for queued input before `deadline`; false at expiry, leaving any input for the next combat pass.
    bool wait_until(Clock::time_point deadline) {
        std::unique_lock<std::mutex> lock(mu_);
        return ready_.wait_until(lock, deadline, [this] { return !queue_.empty(); }) && Clock::now() < deadline;
    }

    /// Datagrams refused since start.
    uint64_t dropped() const {
        std::lock_guard<std::mutex> lock(mu_);
        return dropped_;
    }

private:
    Limits limits_;
    mutable std::mutex mu_;
    std::condition_variable ready_;
    std::deque<InboundDatagram> queue_;
    size_t bytes_ = 0, handshakes_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace aoc::net
