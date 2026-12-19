// Holds the bodies of net/connection/udp_outbox.h; its file comment explains the thing.
#include "net/connection/udp_outbox.h"

#include "net/connection/tunnel_io.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <spdlog/spdlog.h>

namespace aoc::net {

UdpOutbox::UdpOutbox(SOCKET sock, UdpTunnels* tunnels) : sock_(sock), tunnels_(tunnels) {
    queued_.reserve(kMaxQueued);
    thread_ = std::thread([this] { run(); });
}

UdpOutbox::~UdpOutbox() { stop(); }

bool UdpOutbox::send(const uint8_t* data, size_t len, const sockaddr_in& dest) {
    if (len > kMaxDatagram) return false;
    std::unique_lock<std::mutex> lock(mu_);
    // Full: wait for the thread to take the queue. Sending around it would put this datagram ahead of its own
    // connection's queued ones.
    room_.wait(lock, [&] { return stopping_ || queued_.size() < kMaxQueued; });
    if (stopping_) return false;
    auto& datagram = queued_.emplace_back();
    datagram.to = dest;
    datagram.len = static_cast<uint16_t>(len);
    std::memcpy(datagram.bytes.data(), data, len);
    // One wake per burst: the sends that follow, while the thread is still busy with this one, find it awake.
    const bool wake = std::exchange(idle_, false);
    lock.unlock();
    if (wake) wake_.notify_one();
    return true;
}

void UdpOutbox::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = true;
    }
    wake_.notify_one();
    room_.notify_all();
    if (thread_.joinable()) thread_.join();
}

uint64_t UdpOutbox::sent() const {
    std::lock_guard<std::mutex> lock(mu_);
    return sent_;
}

void UdpOutbox::run() {
    std::vector<Datagram> taken;
    taken.reserve(kMaxQueued);
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        while (queued_.empty() && !stopping_) {
            idle_ = true;
            wake_.wait(lock);
        }
        idle_ = false;
        if (queued_.empty()) break;   // stopping, and everything queued before it is sent
        queued_.swap(taken);
        lock.unlock();
        room_.notify_all();
        send_all(taken);
        lock.lock();
        sent_ += taken.size();
        taken.clear();
    }
}

void UdpOutbox::send_all(std::vector<Datagram>& out) {
    // The outer datagrams of one batch: sealed here, on this thread, in queue order (UdpTunnels::seal spends the
    // tunnel's counter in that order).
    thread_local std::array<std::array<uint8_t, udp_tunnel::kMaxOuter>, kBatch> sealed;
    const auto failed = [&](const Datagram& datagram) {
        if (++failures_ > 20 && failures_ % 1000 != 0) return;
        char addr[32] = {};
        inet_ntop(AF_INET, &datagram.to.sin_addr, addr, sizeof(addr));
        spdlog::warn("[Net] >> S>C SEND FAILED to {}:{} (len={}, error={}; {} such this run)", addr,
                     ntohs(datagram.to.sin_port), datagram.len, WSAGetLastError(), failures_);
    };
    for (size_t first = 0; first < out.size(); first += kBatch) {
        const size_t count = std::min(kBatch, out.size() - first);
        // What goes on the wire for each: the bytes and the address, after the tunnel's seal. A datagram the tunnel
        // refuses (stale, nothing heard yet) is left out; UdpTunnels counted it.
        std::array<const uint8_t*, kBatch> bytes{};
        std::array<size_t, kBatch> lengths{};
        std::array<sockaddr_in, kBatch> to{};
        std::array<const Datagram*, kBatch> from{};
        size_t ready = 0;
        for (size_t i = 0; i < count; ++i) {
            const Datagram& datagram = out[first + i];
            if (tunnels_ && UdpTunnels::is_virtual(datagram.to)) {
                const int sealed_len = tunnels_->seal(datagram.bytes.data(), datagram.len, datagram.to,
                                                      sealed[ready].data(), to[ready]);
                if (sealed_len < 0) continue;
                bytes[ready] = sealed[ready].data();
                lengths[ready] = static_cast<size_t>(sealed_len);
            } else {
                bytes[ready] = datagram.bytes.data();
                lengths[ready] = datagram.len;
                to[ready] = datagram.to;
            }
            from[ready] = &datagram;
            ++ready;
        }
#ifdef _WIN32
        for (size_t i = 0; i < ready; ++i) {
            const int sent = ::sendto(sock_, reinterpret_cast<const char*>(bytes[i]), static_cast<int>(lengths[i]), 0,
                                      reinterpret_cast<const sockaddr*>(&to[i]), sizeof(to[i]));
            if (sent > 0) count_udp_out(static_cast<uint64_t>(sent));
            else failed(*from[i]);
        }
#else
        std::array<iovec, kBatch> iov{};
        std::array<mmsghdr, kBatch> messages{};
        for (size_t i = 0; i < ready; ++i) {
            iov[i].iov_base = const_cast<uint8_t*>(bytes[i]);
            iov[i].iov_len = lengths[i];
            messages[i].msg_hdr.msg_name = &to[i];
            messages[i].msg_hdr.msg_namelen = sizeof(to[i]);
            messages[i].msg_hdr.msg_iov = &iov[i];
            messages[i].msg_hdr.msg_iovlen = 1;
        }
        // sendmmsg stops at the first datagram that fails: that one is logged and skipped, the rest sent on.
        for (size_t done = 0; done < ready;) {
            const int sent = ::sendmmsg(sock_, messages.data() + done, static_cast<unsigned>(ready - done), 0);
            if (sent == 0) break;   // never for a datagram socket; no spin if it were
            if (sent < 0) {
                if (errno == EINTR) continue;
                failed(*from[done]);
                ++done;
                continue;
            }
            for (int i = 0; i < sent; ++i) count_udp_out(messages[done + static_cast<size_t>(i)].msg_len);
            done += static_cast<size_t>(sent);
        }
#endif
    }
}

}  // namespace aoc::net
