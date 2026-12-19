// Included inside GameServer (net/game_server.h). Relay mode: the emulator
// standing between the client and a real server, forwarding both ways and
// reading everything that passes.
//
// This is the instrument, not a feature. Every capture in pcaps/ exists
// because this path forwarded a real session and wrote down what went by,
// and most of what docs/ knows about the wire format was read out of those
// captures. It is dormant -- no script starts it, `--udp-proxy` turns it on
// and the XClient service can turn it on at runtime -- and it has not been
// touched in five months.
//
// It is gathered here rather than deleted for exactly that reason. Deleting
// the tool that produced the evidence to tidy a directory is a bad trade,
// and having it in one labelled file costs nothing and makes the decision to
// drop it later no harder than it is today.
//
// CORRECTION (2026-09-22): `try_parse_bunch` was filed here too, on the
// claim that `upstream_loop` was its only caller. It is not -- it is also
// the native inbound parser, called from `handle_game_data` for every packet
// a client sends. It lives in game_server_inbound.inl now. What remains
// below really is relay-only: the DNS lookup for the upstream target, and
// the loop that reads from it.
//
// The relay's own members -- `upstream_sock_`, `upstream_addr_`,
// `upstream_thread_`, `relay_active_` -- stay in game_server.h with the
// other sockets and threads, where the constructor and `start()` reach them.

// ── DNS resolution (relay mode) ─────────────────────────────────────
bool resolve_relay_target() {
    const auto target = aoc::util::parse_host_port(config_.relay_target, static_cast<uint16_t>(config_.port));
    if (!target) {
        spdlog::error("[GameServer] Relay target '{}' is not host:port with a port from 1 to 65535",
                      config_.relay_target);
        return false;
    }
    const std::string host = target->host;
    const int port = target->port;
    spdlog::info("[GameServer] Resolving '{}':{} ...", host, port);
    struct addrinfo hints{}, *result = nullptr;
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result);
    if (rc != 0 || !result) {
        spdlog::error("[GameServer] DNS failed for '{}': {}", host, gai_strerror(rc));
        return false;
    }
    // Defensive: hints.ai_family=AF_INET should guarantee IPv4 only, but
    // some libc implementations have returned AF_INET6 under odd configs.
    // Reject anything that isn't IPv4 rather than reinterpret-cast into UB.
    if (result->ai_family != AF_INET) {
        spdlog::error("[GameServer] DNS for '{}' returned non-IPv4 family {}",
                      host, result->ai_family);
        freeaddrinfo(result);
        return false;
    }
    upstream_addr_ = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
    freeaddrinfo(result);
    char ip_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &upstream_addr_.sin_addr, ip_str, sizeof(ip_str));
    spdlog::info("[GameServer] Resolved: {} -> {}:{}", config_.relay_target, ip_str, ntohs(upstream_addr_.sin_port));
    return true;
}


// ── Upstream receive loop (relay mode only) ─────────────────────────

void upstream_loop() {
    uint8_t buf[65536];
    sockaddr_in from_addr{};

    spdlog::info("[GameServer] Upstream loop started");

    while (running_) {
#ifdef _WIN32
        int addr_len = sizeof(from_addr);
        int recv_len = recvfrom(upstream_sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                reinterpret_cast<sockaddr*>(&from_addr), &addr_len);
#else
        socklen_t addr_len = sizeof(from_addr);
        int recv_len = recvfrom(upstream_sock_, buf, sizeof(buf), 0,
                                reinterpret_cast<sockaddr*>(&from_addr), &addr_len);
#endif
        if (recv_len <= 0) continue;

        std::string remote = addr_key(from_addr);
        uint64_t seq = ++pkt_s2c_;

        spdlog::info("[GameServer] << S>C #{} from {} {}B", seq, remote, recv_len);
        // The retail Challenge/Response/Ack carry the entry token: no dump, no proxy log for a handshake datagram.
        const bool handshake_datagram = ue5_hs::is_handshake_datagram(buf, static_cast<size_t>(recv_len));
        if (!handshake_datagram)
            spdlog::trace("[GameServer]    hex: {}", ue5::hex_dump(buf, recv_len, 512));

        // Parse handshake for logging
        ue5_hs::HandshakePacket hpkt;
        if (ue5_hs::parse(buf, static_cast<size_t>(recv_len), hpkt) && hpkt.is_handshake) {
            spdlog::info("[GameServer] RELAY S>C Handshake type={} ({}) count={} ts={:.6f}",
                         hpkt.packet_type,
                         hpkt.packet_type == 1 ? "Challenge" :
                         hpkt.packet_type == 3 ? "Ack" :
                         hpkt.packet_type == 4 ? "Restart" : "?",
                         hpkt.sent_count, hpkt.timestamp);
            spdlog::info("[GameServer] RELAY   cookie: {}",
                         ue5::hex_dump(hpkt.cookie, ue5_hs::COOKIE_SIZE, 40));
        } else if (!hpkt.is_handshake && recv_len > 10) {
            // Parse data packet header for analysis
            size_t eff = ue5::strip_termination(buf, recv_len);
            size_t doff = 38; // OUTER_BITS
            if (eff > doff + 64) {
                uint32_t pk = static_cast<uint32_t>(ue5::read_bits(buf, recv_len, doff, 32));
                uint16_t dseq = (pk >> 18) & 0x3FFF;
                uint16_t dack = (pk >> 4) & 0x3FFF;
                uint16_t dhist = (pk & 0xF) + 1;
                for (uint16_t hi = 0; hi < dhist; ++hi)
                    ue5::read_bits(buf, recv_len, doff, 32);
                // Skip AoC custom field (48 bits = 6 bytes) BEFORE PacketInfo
                if (doff + 48 <= eff) {
                    uint8_t cf[6];
                    for (int ci = 0; ci < 6; ++ci)
                        cf[ci] = static_cast<uint8_t>(ue5::read_bits(buf, recv_len, doff, 8));
                    spdlog::debug("[GameServer] RELAY   custom field: {:02x} {:02x} {:02x} {:02x} {:02x} {:02x}",
                                 cf[0], cf[1], cf[2], cf[3], cf[4], cf[5]);
                }
                // PacketInfo. The frame-time flag, and the FrameTimeByte
                // a server writes after a set one, exist only inside it
                // (net/connection/packet_info.h, the receive path's rule
                // too). Read on every packet, they put the bunches of a
                // packet without PacketInfo one bit late, nine when the
                // first bunch bit was 1.
                const auto dinfo = aoc::net::read_packet_info(buf, recv_len, doff,
                                                              aoc::net::PacketDirection::ServerToClient);
                const bool dp = dinfo.present, ds = dinfo.has_server_frame_time;
                const uint8_t dft = dinfo.frame_time;
                size_t bb = (eff > doff) ? eff - doff : 0;
                spdlog::info("[GameServer] RELAY S>C Data {}B Seq={} Ack={} Hist={} PktI={} SrvFT={}/{} Bunch={}b",
                             recv_len, dseq, dack, dhist, dp, ds, dft, bb);
                // Dump first bunch header bits
                if (bb > 0) {
                    std::string bstr;
                    size_t show = std::min(bb, size_t(200));
                    for (size_t bi = 0; bi < show; ++bi) {
                        size_t bidx = (doff + bi) / 8;
                        int bbit = (doff + bi) % 8;
                        if (bidx < static_cast<size_t>(recv_len))
                            bstr += ((buf[bidx] >> bbit) & 1) ? '1' : '0';
                        if ((bi + 1) % 8 == 0) bstr += ' ';
                    }
                    spdlog::info("[GameServer] RELAY   bunch bits: {}", bstr);
                    // Try parse bunch
                    try_parse_bunch(buf, recv_len, eff, doff);
                }
            } else {
                spdlog::info("[GameServer] RELAY S>C Data {}B (short)", recv_len);
            }
        }

        if (!handshake_datagram && ProxyLogger::instance().enabled())
            ProxyLogger::instance().log_udp("S>C", remote, buf, recv_len, "");

        sockaddr_in dest{};
        bool have_client = false;
        {
            std::lock_guard<std::mutex> lk(client_mu_);
            if (client_known_) {
                dest = last_client_addr_;
                have_client = true;
            }
        }

        if (have_client) {
            int sent = sendto(sock_, reinterpret_cast<const char*>(buf), recv_len, 0,
                              reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
            if (sent <= 0)
                spdlog::warn("[GameServer] Relay to client FAILED");
            else
                spdlog::info("[GameServer]    -> relayed {}B to client", sent);
        } else {
            spdlog::warn("[GameServer] S>C but no client known — dropping");
        }
    }
    spdlog::info("[GameServer] Upstream loop ended");
}
