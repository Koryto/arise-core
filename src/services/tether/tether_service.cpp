#include "services/tether/tether_service.h"

// The tether service's definitions, moved out of tether_service.h: the varint and field helpers
// (tether::proto), the wire header and message codecs (tether::wire) and TetherServiceImpl's
// member functions. The header keeps their declarations.

#include <algorithm>
#include <utility>

#include <nlohmann/json.hpp>

namespace tether {

namespace proto {

void varint_encode(std::vector<uint8_t>& out, uint64_t v) {
    do {
        uint8_t b = static_cast<uint8_t>(v & 0x7F);
        v >>= 7;
        if (v) b |= 0x80;
        out.push_back(b);
    } while (v);
}

uint64_t varint_decode(const uint8_t* buf, size_t len, size_t& off) {
    uint64_t r = 0;
    int shift  = 0;
    while (off < len) {
        uint8_t b = buf[off++];
        r |= static_cast<uint64_t>(b & 0x7F) << shift;
        if (!(b & 0x80)) return r;
        shift += 7;
        if (shift >= 64) break;
    }
    return r;
}

void field_string(std::vector<uint8_t>& out, uint32_t fn, const std::string& s) {
    varint_encode(out, (static_cast<uint64_t>(fn) << 3) | 2);
    varint_encode(out, s.size());
    out.insert(out.end(), s.begin(), s.end());
}

void field_bytes(std::vector<uint8_t>& out, uint32_t fn,
                 const std::vector<uint8_t>& b) {
    varint_encode(out, (static_cast<uint64_t>(fn) << 3) | 2);
    varint_encode(out, b.size());
    out.insert(out.end(), b.begin(), b.end());
}

void field_message(std::vector<uint8_t>& out, uint32_t fn,
                   const std::vector<uint8_t>& m) {
    varint_encode(out, (static_cast<uint64_t>(fn) << 3) | 2);
    varint_encode(out, m.size());
    out.insert(out.end(), m.begin(), m.end());
}

std::vector<Field> decode(const uint8_t* buf, size_t len) {
    std::vector<Field> out;
    size_t off = 0;
    while (off < len) {
        const size_t saved = off;
        const uint64_t tag = varint_decode(buf, len, off);
        if (off == saved) break;

        Field f;
        f.field_number = static_cast<uint32_t>(tag >> 3);
        f.wire_type    = static_cast<int>(tag & 7);

        if (f.wire_type == 0) {
            f.varint_value = varint_decode(buf, len, off);
        } else if (f.wire_type == 2) {
            const uint64_t sz = varint_decode(buf, len, off);
            // `sz <= len - off`, not `off + sz <= len`: a length near 2^64 wraps that sum
            // (off <= len always holds here, varint_decode only advances inside the buffer).
            if (sz <= len - off) {
                f.bytes_value.assign(buf + off,
                                     buf + off + static_cast<size_t>(sz));
                off += static_cast<size_t>(sz);
            }
        } else if (f.wire_type == 1) {
            if (off + 8 <= len) off += 8;  // fixed64 — skip
        } else if (f.wire_type == 5) {
            if (off + 4 <= len) off += 4;  // fixed32 — skip
        } else {
            break;  // unknown wire type — stop cleanly
        }
        out.push_back(std::move(f));
    }
    return out;
}

}  // namespace proto

namespace wire {

const char* msg_name(MsgId id) noexcept {
    switch (id) {
    case MsgId::data:        return "Data";
    case MsgId::ack:         return "ACK";
    case MsgId::ask_window:  return "AskWindow";
    case MsgId::tell_window: return "TellWindow";
    case MsgId::connect:     return "Connect";
    default:                 return "?";
    }
}

int64_t r64(const uint8_t* p) noexcept {
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i) u = (u << 8) | p[i];
    return static_cast<int64_t>(u);
}

std::vector<uint8_t> encode(const Header& h) {
    std::vector<uint8_t> b(HEADER_SIZE, 0);
    w32(b.data() +  0, h.magic_number);
    w32(b.data() +  4, h.session_id);
    w32(b.data() +  8, h.window_size);
    w16(b.data() + 12, h.fragment_number);
    w16(b.data() + 14, h.data_length);
    w64(b.data() + 16, h.sequence_number);
    w64(b.data() + 24, h.next_expected_recv_seq);
    w64(b.data() + 32, h.timestamp_msec);
    return b;
}

bool decode(const uint8_t* buf, size_t len, Header& out) {
    if (len < HEADER_SIZE) return false;
    out.magic_number           = r32(buf +  0);
    out.session_id             = r32(buf +  4);
    out.window_size            = r32(buf +  8);
    out.fragment_number        = r16(buf + 12);
    out.data_length            = r16(buf + 14);
    out.sequence_number        = r64(buf + 16);
    out.next_expected_recv_seq = r64(buf + 24);
    out.timestamp_msec         = r64(buf + 32);
    return true;
}

std::vector<uint8_t> Message::encode() const {
        using namespace tether::proto;
        std::vector<uint8_t> out;
        for (const auto& [k, v] : tags) {
            std::vector<uint8_t> entry;
            field_string(entry, 1, k);
            field_string(entry, 2, v);
            field_message(out, 1, entry);
        }
        if (!data_string.empty()) field_string(out, 2, data_string);
        if (!data_bytes.empty())  field_bytes (out, 3, data_bytes);
        return out;
}

Message Message::decode(const uint8_t* buf, size_t len) {
        using namespace tether::proto;
        Message msg;
        for (const auto& f : proto::decode(buf, len)) {
            if (f.field_number == 1 && f.wire_type == 2) {
                std::string k, v;
                for (const auto& ef : proto::decode(
                         f.bytes_value.data(), f.bytes_value.size())) {
                    if      (ef.field_number == 1 && ef.wire_type == 2) k = ef.as_string();
                    else if (ef.field_number == 2 && ef.wire_type == 2) v = ef.as_string();
                }
                if (!k.empty()) msg.tags[k] = v;
            } else if (f.field_number == 2 && f.wire_type == 2) {
                msg.data_string = f.as_string();
            } else if (f.field_number == 3 && f.wire_type == 2) {
                msg.data_bytes = f.bytes_value;
            }
        }
        return msg;
}

}  // namespace wire

}  // namespace tether

void TetherSession::store_sent(int64_t seq, const std::vector<uint8_t>& payload) {
        if (seq < 0) return;
        auto& slot = sent_payloads[static_cast<size_t>(seq) % SENT_WINDOW];
        slot.payload = payload;
        slot.sequence_number = seq;
}

const std::vector<uint8_t>* TetherSession::get_sent(int64_t seq) const {
        if (seq < 0) return nullptr;
        const auto& slot = sent_payloads[static_cast<size_t>(seq) % SENT_WINDOW];
        return slot.sequence_number == seq && !slot.payload.empty() ? &slot.payload : nullptr;
}

void TetherServiceImpl::set_ics_endpoint(std::string host, uint16_t port, bool use_tls) {
        ics_host_ = std::move(host);
        ics_port_ = port;
        ics_use_tls_ = use_tls;
}

namespace tether {

std::optional<GameSession> parse_session_line(std::string_view line) {
    const auto j = nlohmann::json::parse(line.begin(), line.end(), nullptr, /*allow_exceptions=*/false);
    if (!j.is_object()) return std::nullopt;
    const auto field = [&j](const char* key) -> std::optional<std::string> {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_string() || it->get_ref<const std::string&>().empty()) return std::nullopt;
        return it->get<std::string>();
    };
    auto token = field("game_token");
    auto user  = field("username");
    if (!token || !user) return std::nullopt;
    return GameSession{std::move(*token), std::move(*user)};
}

LineStatus read_bounded_line(std::istream& in, std::string& out, size_t max) {
    out.clear();
    bool too_long = false, any = false;
    for (char c; in.get(c);) {
        any = true;
        if (c == '\n') {
            if (too_long) { out.clear(); return LineStatus::too_long; }
            if (!out.empty() && out.back() == '\r') out.pop_back();
            return LineStatus::line;
        }
        if (out.size() < max) out.push_back(c); else too_long = true;
    }
    if (too_long) { out.clear(); return LineStatus::too_long; }
    return any ? LineStatus::line : LineStatus::eof;  // an unterminated last line still counts
}

std::optional<OpenSessionTokens> open_session_tokens(bool launcher_managed, const GameSession* session) {
    if (!launcher_managed)
        return OpenSessionTokens{"emulator-ics-token-deadbeef", "emulator-refresh-deadbeef", "emulator-auth0-deadbeef"};
    if (!session) return std::nullopt;
    return OpenSessionTokens{session->game_token, LAUNCHER_MANAGED, LAUNCHER_MANAGED};
}

std::string loggable_tag_value(const std::string& key, const std::string& value) {
    if (key == "auth_token" || key == "refresh_token" || key == "auth0_accesstoken")
        return "<" + std::to_string(value.size()) + " chars>";
    return value;
}

} // namespace tether

void TetherServiceImpl::set_game_session(tether::GameSession session) {
    std::lock_guard lock(game_session_mu_);
    game_session_ = std::move(session);
}

std::string TetherServiceImpl::advertised_auth_endpoint() const {
        std::string host = ics_host_;
        if (ics_use_tls_ && (host == "127.0.0.1" || host == "::1" || host == "0.0.0.0"))
            host = "localhost";
        std::string url = std::string(ics_use_tls_ ? "https://" : "http://") + host;
        if (ics_port_ != (ics_use_tls_ ? 443 : 80)) url += ":" + std::to_string(ics_port_);
        return url;
}

bool TetherServiceImpl::start(uint16_t port) {
        // Initialise Winsock (ref-counted, safe to call multiple times)
        WSADATA wsa{};
        ::WSAStartup(MAKEWORD(2, 2), &wsa);

        socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == INVALID_SOCKET) {
            spdlog::error("[Tether] socket() failed: {}", ::WSAGetLastError());
            return false;
        }

        // No SO_REUSEADDR: on Windows it lets any other process bind the same port and take the client's datagrams
        // (UDP has no TIME_WAIT, so a restart needs no reuse either). SO_EXCLUSIVEADDRUSE keeps such a second bind out.
#ifdef _WIN32
        const int exclusive = 1;
        ::setsockopt(socket_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                     reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#endif

        // Loopback only: the client and the launcher talk to the tether through 127.0.0.1 (docs/tether-distribution.md);
        // bound on INADDR_ANY it answered the network, the session's game token included.
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_port        = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (::bind(socket_,
                   reinterpret_cast<const sockaddr*>(&addr),
                   sizeof(addr)) == SOCKET_ERROR) {
            spdlog::error("[Tether] bind() failed on UDP:{}: {}",
                          port, ::WSAGetLastError());
            ::closesocket(socket_);
            socket_ = INVALID_SOCKET;
            return false;
        }

        // Read back the actual port (in case 0 was passed)
        sockaddr_in bound{};
        socklen_t blen = sizeof(bound);   // int on Winsock, unsigned on POSIX
        ::getsockname(socket_,
                      reinterpret_cast<sockaddr*>(&bound), &blen);
        port_ = ntohs(bound.sin_port);

        running_ = true;
        thread_  = std::thread([this] { recv_loop(); });
        spdlog::info("[Tether] UDP ARQ server bound on 127.0.0.1:{}", port_);
        return true;
}

void TetherServiceImpl::stop() {
        if (!running_.exchange(false)) return;
        // Wake the blocking recvfrom with a loopback datagram
        if (socket_ != INVALID_SOCKET) {
            sockaddr_in self{};
            self.sin_family      = AF_INET;
            self.sin_port        = htons(port_);
            self.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            ::sendto(socket_, nullptr, 0, 0,
                     reinterpret_cast<const sockaddr*>(&self), sizeof(self));
        }
        if (thread_.joinable()) thread_.join();
        if (socket_ != INVALID_SOCKET) {
            ::closesocket(socket_);
            socket_ = INVALID_SOCKET;
        }
        spdlog::info("[Tether] stopped");
}

int64_t TetherServiceImpl::now_msec() noexcept {
        using namespace std::chrono;
        return duration_cast<milliseconds>(
                   system_clock::now().time_since_epoch()).count();
}

std::string TetherServiceImpl::peer_str(const sockaddr_in& p) {
        char ip[INET_ADDRSTRLEN]{};
        ::inet_ntop(AF_INET, &p.sin_addr, ip, sizeof(ip));
        return std::string(ip) + ":" + std::to_string(ntohs(p.sin_port));
}

std::string TetherServiceImpl::hex_dump(const uint8_t* data, size_t len, size_t max_bytes) {
        std::ostringstream oss;
        const size_t n = std::min(len, max_bytes);
        for (size_t i = 0; i < n; ++i) {
            oss << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<unsigned>(data[i]);
            if (i + 1 < n) oss << ' ';
        }
        if (len > max_bytes) oss << "... (" << len << "B)";
        return oss.str();
}

uint32_t TetherServiceImpl::build_magic(uint8_t ver, tether::wire::MsgId id) noexcept {
        return (tether::wire::APP_NUMBER << 16) |
               (static_cast<uint32_t>(ver) << 8) |
                static_cast<uint32_t>(id);
}

std::vector<uint8_t> TetherServiceImpl::pkt_connect_response(const TetherSession& s) {
        tether::wire::Header h{};
        h.magic_number           = build_magic(s.version, tether::wire::MsgId::connect);
        h.session_id             = s.session_id;
        h.window_size            = 64;
        h.sequence_number        = 0;
        h.next_expected_recv_seq = s.recv_seq;
        h.timestamp_msec         = now_msec();
        auto pkt = tether::wire::encode(h);

        if (s.version >= 2) {
            static constexpr char     PID[]    = "launcher-id-101";
            static constexpr uint32_t PID_LEN  = sizeof(PID) - 1;
            uint8_t lb[4];
            tether::wire::w32(lb, PID_LEN);
            pkt.insert(pkt.end(), lb, lb + 4);
            pkt.insert(pkt.end(),
                       reinterpret_cast<const uint8_t*>(PID),
                       reinterpret_cast<const uint8_t*>(PID) + PID_LEN);
        }
        return pkt;
}

std::vector<uint8_t> TetherServiceImpl::pkt_ack(const TetherSession& s) {
        tether::wire::Header h{};
        h.magic_number           = build_magic(s.version, tether::wire::MsgId::ack);
        h.session_id             = s.session_id;
        h.window_size            = 64;
        h.sequence_number        = s.recv_seq;
        h.next_expected_recv_seq = s.recv_seq + 1;
        h.timestamp_msec         = now_msec();
        return tether::wire::encode(h);
}

std::vector<uint8_t> TetherServiceImpl::pkt_tell_window(const TetherSession& s) {
        tether::wire::Header h{};
        h.magic_number           = build_magic(s.version, tether::wire::MsgId::tell_window);
        h.session_id             = s.session_id;
        h.window_size            = 64;
        h.next_expected_recv_seq = s.recv_seq + 1;
        h.timestamp_msec         = now_msec();
        return tether::wire::encode(h);
}

std::vector<uint8_t> TetherServiceImpl::pkt_data(TetherSession& s,
                                                 const std::vector<uint8_t>& payload) {
        tether::wire::Header h{};
        h.magic_number           = build_magic(s.version, tether::wire::MsgId::data);
        h.session_id             = s.session_id;
        h.window_size            = 64;
        h.data_length            = static_cast<uint16_t>(payload.size());
        h.sequence_number        = s.send_seq++;
        h.next_expected_recv_seq = s.recv_seq + 1;
        h.timestamp_msec         = now_msec();
        // Store payload in ring buffer so we can retransmit on AskWindow
        s.store_sent(h.sequence_number, payload);
        auto pkt = tether::wire::encode(h);
        pkt.insert(pkt.end(), payload.begin(), payload.end());
        return pkt;
}

void TetherServiceImpl::send_raw(const std::vector<uint8_t>& pkt, const sockaddr_in& peer) {
        const int n = ::sendto(
            socket_,
            reinterpret_cast<const char*>(pkt.data()),
            static_cast<int>(pkt.size()),
            0,
            reinterpret_cast<const sockaddr*>(&peer),
            sizeof(peer));
        if (n == SOCKET_ERROR)
            spdlog::error("[Tether] sendto error: {}", ::WSAGetLastError());
}

void TetherServiceImpl::recv_loop() {
        std::vector<uint8_t> buf(65535);
        while (running_) {
            sockaddr_in peer{};
            socklen_t plen = sizeof(peer);   // int on Winsock, unsigned on POSIX
            const int n = ::recvfrom(
                socket_,
                reinterpret_cast<char*>(buf.data()),
                static_cast<int>(buf.size()),
                0,
                reinterpret_cast<sockaddr*>(&peer),
                &plen);

            if (!running_) break;
            if (n == SOCKET_ERROR) {
                const int err = ::WSAGetLastError();
                if (err == WSAEINTR || err == WSAEWOULDBLOCK) continue;
                spdlog::error("[Tether] recvfrom error: {}", err);
                continue;
            }
            if (n > 0 && !tether::is_loopback_peer(peer)) {
                spdlog::warn("[Tether] a datagram from {} is not from this machine: dropped", peer_str(peer));
                continue;
            }
            if (n > 0) dispatch(buf.data(), static_cast<size_t>(n), peer);
        }
}

void TetherServiceImpl::dispatch(const uint8_t* buf, size_t len, const sockaddr_in& peer) {
        tether::wire::Header hdr{};
        if (!tether::wire::decode(buf, len, hdr) || !hdr.is_valid()) return;

        spdlog::info("[Tether] RX {} {} session={} seq={} nextRecv={} window={}",
                     peer_str(peer),
                     tether::wire::msg_name(hdr.msg_id()),
                     hdr.session_id,
                     hdr.sequence_number,
                     hdr.next_expected_recv_seq,
                     hdr.window_size);

        const uint8_t* payload     = buf + tether::wire::HEADER_SIZE;
        const size_t   payload_len =
            len > tether::wire::HEADER_SIZE ? len - tether::wire::HEADER_SIZE : 0;

        switch (hdr.msg_id()) {
        case tether::wire::MsgId::connect:
            on_connect(hdr, payload, payload_len, peer);
            break;

        case tether::wire::MsgId::data:
            if (session_.connected && session_.session_id == hdr.session_id)
                on_data(hdr, payload, payload_len);
            else
                spdlog::warn("[Tether] Data for unknown session {}", hdr.session_id);
            break;

        case tether::wire::MsgId::ack:
            // ACKs advance the send window; no retransmit needed in emulator
            break;

        case tether::wire::MsgId::ask_window:
            if (session_.connected && session_.session_id == hdr.session_id) {
                // hdr.next_expected_recv_seq is the seq the client wants from us.
                // If we've already sent it, retransmit it; otherwise TellWindow.
                const int64_t wanted = hdr.next_expected_recv_seq;
                if (wanted < session_.send_seq) {
                    // Client wants a seq we already sent — retransmit it.
                    const auto* payload = session_.get_sent(wanted);
                    if (payload) {
                        spdlog::debug("[Tether] AskWindow: retransmitting seq={}", wanted);
                        // Re-build the data packet with the stored payload
                        tether::wire::Header rh{};
                        rh.magic_number           = build_magic(session_.version,
                                                                 tether::wire::MsgId::data);
                        rh.session_id             = session_.session_id;
                        rh.window_size            = 64;
                        rh.data_length            = static_cast<uint16_t>(payload->size());
                        rh.sequence_number        = wanted;
                        rh.next_expected_recv_seq = session_.recv_seq + 1;
                        rh.timestamp_msec         = now_msec();
                        auto pkt = tether::wire::encode(rh);
                        pkt.insert(pkt.end(), payload->begin(), payload->end());
                        send_raw(pkt, session_.peer);
                    } else {
                        send_raw(pkt_tell_window(session_), session_.peer);
                    }
                } else {
                    // Client wants data we haven't sent yet.
                    // On the first such request, proactively push
                    // reply_game_client_connection_info so the client learns
                    // the ICS gRPC endpoint and advances its tether state
                    // machine.  This also resets the TimeoutTetherRequest
                    // timer inside the game (~6 min from reply_open_session
                    // if no Data is received).  Subsequent AskWindow rounds
                    // get a plain TellWindow.
                    if (!session_.connection_info_pushed) {
                        session_.connection_info_pushed = true;
                        spdlog::info("[Tether] AskWindow: proactively pushing "
                                     "reply_game_client_connection_info "
                                     "(ICS={}:{})", ics_host_, ics_port_);
                        const std::string port_s = std::to_string(ics_port_);
                        tether::wire::Message ci;
                        ci.tags["message_type_name"]  = "reply_game_client_connection_info";
                        ci.tags["type"]               = "reply_game_client_connection_info";
                        ci.tags["result"]             = "ok";
                        ci.tags["ics_host"]           = ics_host_;
                        ci.tags["ics_port"]           = port_s;
                        ci.tags["ics_endpoint"]       = ics_host_ + ":" + port_s;
                        ci.tags["ics_address"]        = ics_host_ + ":" + port_s;
                        ci.tags["connection_address"] = ics_host_ + ":" + port_s;
                        ci.tags["connection_host"]    = ics_host_;
                        ci.tags["connection_port"]    = port_s;
                        send_reply(session_, ci);
                    } else {
                        send_raw(pkt_tell_window(session_), session_.peer);
                    }
                }
            }
            break;

        case tether::wire::MsgId::tell_window:
            if (session_.connected && session_.session_id == hdr.session_id)
                session_.window_size = hdr.window_size;
            break;

        default:
            spdlog::warn("[Tether] Unknown MsgId 0x{:02x}  hex={}",
                         static_cast<int>(hdr.msg_id()),
                         hex_dump(buf, std::min(len, size_t(16))));
            break;
        }
}

void TetherServiceImpl::on_connect(const tether::wire::Header& hdr,
                                   const uint8_t* payload, size_t plen,
                                   const sockaddr_in& peer) {
        // Parse Connect payload: [int32BE addrLen + addrBytes] [int32BE pidLen + pidBytes]
        size_t off = 0;
        std::string remote_addr, processor_id;

        if (off + 4 <= plen) {
            const uint32_t alen = tether::wire::r32(payload + off); off += 4;
            if (off + alen <= plen) {
                remote_addr.assign(reinterpret_cast<const char*>(payload + off), alen);
                off += alen;
            }
        }
        if (hdr.version() >= 2 && off + 4 <= plen) {
            const uint32_t pil = tether::wire::r32(payload + off); off += 4;
            if (off + pil <= plen) {
                processor_id.assign(reinterpret_cast<const char*>(payload + off), pil);
            }
        }

        spdlog::info("[Tether] Connect: remote='{}' processorId='{}' ver={}",
                     remote_addr, processor_id, hdr.version());

        // Accept the session (single-session: replace any previous, including its sent ring)
        session_ = TetherSession{};
        session_.session_id              = hdr.session_id;
        session_.recv_seq                = hdr.sequence_number;
        session_.send_seq                = 0;
        session_.window_size             = hdr.window_size > 0 ? hdr.window_size : 64;
        session_.version                 = hdr.version();
        session_.connection_info_pushed  = false;
        session_.peer        = peer;
        session_.connected   = true;

        send_raw(pkt_connect_response(session_), peer);
        spdlog::info("[Tether] Session {} established (ver={} window={})",
                     session_.session_id, session_.version, session_.window_size);
}

void TetherServiceImpl::on_data(const tether::wire::Header& hdr,
                               const uint8_t* payload, size_t plen) {
        session_.recv_seq = hdr.sequence_number;
        send_raw(pkt_ack(session_), session_.peer);  // ACK before processing

        if (plen == 0) return;

        auto msg = tether::wire::Message::decode(payload, plen);

        // Debug: log all tags
        spdlog::debug("[Tether] TetherMessage tags={} data_string={}B data_bytes={}B",
                      msg.tags.size(), msg.data_string.size(), msg.data_bytes.size());
        for (const auto& [k, v] : msg.tags)
            spdlog::debug("[Tether]   [{}] = '{}'", k, tether::loggable_tag_value(k, v));

        // Dispatch on message_type_name tag
        auto it = msg.tags.find("message_type_name");
        if (it == msg.tags.end()) {
            spdlog::warn("[Tether] TetherMessage missing 'message_type_name' — ignoring");
            return;
        }

        const std::string& type = it->second;
        spdlog::info("[Tether] Dispatch '{}'", type);

        if      (type == "request_open_session")
            handle_open_session(msg);
        else if (type == "request_close_session")
            handle_close_session(msg);
        else if (type == "request_echo")
            handle_echo(msg);
        else if (type == "request_game_client_connection_info")
            handle_connection_info(msg);
        else
            spdlog::warn("[Tether] Unknown message type '{}'", type);
}

void TetherServiceImpl::handle_open_session(const tether::wire::Message& req) {
        // AOC_TETHER_REPLY_DELAY_MS: hold the session reply back.
        //
        // TESTED AND INCONCLUSIVE at 4000 ms: the tether does delay and send,
        // but the client's log stops at Tether_SendRequestOpenSession and it
        // never processes the late reply -- it does not survive the wait, so
        // the disappearance of "Lobby cannot transition" is a non-event rather
        // than a success.  The premise is also weak on the numbers: the HUD
        // went ENTRY -> Title, not ENTRY -> ConnectingToRealm, and delaying the
        // reply only changes when the impossible transition is attempted, not
        // which state the HUD chose beforehand.  Kept as a probe; try much
        // smaller values if revisiting.
        //
        // On loopback we answer in well under a millisecond, and the client's
        // lobby HUD cannot keep up: its own log shows the session reply driving
        // a transition to ELobbyUIState::Connected at 12.709 while the HUD only
        // reached Title at 12.647 and the title level finished loading at
        // 12.655.  Connected is not reachable from Title (see
        // docs/lobby-state-machine.md), the transition is refused, and the
        // client then renders nothing and crashes.  Against a real server the
        // round trip would have given the HUD time to leave ENTRY for
        // ConnectingToRealm, from which Connected IS legal.
        // AOC_TETHER_REPLY_DELAY_MS, via dev_settings (config/dev_settings.h).
        // Cached on first read rather than re-read every call as before --
        // the env var does not change while the process runs, so this is not
        // an observable difference (docs/dev-settings.md).
        if (const uint32_t ms = aoc::config::dev_settings::uint("AOC_TETHER_REPLY_DELAY_MS"); ms > 0) {
            spdlog::warn("[Tether] delaying open_session reply by {} ms", ms);
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }
        spdlog::info("[Tether] open_session: sending seq=0 (echo) + seq=1 (reply_open_session)");

        // ── Shared auth tags ─────────────────────────────────────────────────
        // Auth tokens (emulated — real values come from a real auth server)
        const std::string auth_endpoint   = advertised_auth_endpoint();
        // Session mode (--session-stdin): the launcher's game token, placeholders for the rest.
        // No session yet: result=error with no tokens. Nothing in docs/ or the dumps names a
        // retail error value for reply_open_session; "error" is the value PLAN.md 4.1 specifies,
        // the counterpart of the "ok" below (this file, result tags).
        std::optional<tether::OpenSessionTokens> tokens;
        {
            std::lock_guard lock(game_session_mu_);
            tokens = tether::open_session_tokens(launcher_managed_, game_session_ ? &*game_session_ : nullptr);
        }
        if (!tokens) {
            spdlog::warn("[Tether] open_session: the launcher has not handed over a session; replying result=error");
            tether::wire::Message err;
            err.tags["message_type_name"] = "reply_open_session";
            err.tags["type"]              = "reply_open_session";
            err.tags["result"]            = "error";
            send_reply(session_, err);
            return;
        }
        const std::string& auth_token    = tokens->auth_token;
        const std::string& refresh_token = tokens->refresh_token;
        const std::string& auth0_token   = tokens->auth0_accesstoken;

        // ── seq=0: echo the client's request back (receipt confirmation) ─────
        tether::wire::Message echo;
        echo.tags              = req.tags;        // echo correlation tags (incl. message_type_name)
        echo.data_string       = req.data_string;
        echo.data_bytes        = req.data_bytes;
        echo.tags["auth_endpoint"]           = auth_endpoint;
        echo.tags["auth_token"]              = auth_token;
        echo.tags["refresh_token"]           = refresh_token;
        echo.tags["auth0_accesstoken"]       = auth0_token;
        echo.tags["user_agent_prefix"]       = "AOC/1.0";
        echo.tags["grpc_metadata_magic_key"] = "x-ics-auth";
        echo.tags["grpc_metadata_magic_val"] = "emulator-magic";

        // Note on the XClient gRPC channel, from measuring against the retail
        // client (2026-09-07).  Its config is partly built from these tags --
        // grpc_metadata_magic_key/val and user_agent_prefix come back verbatim
        // in the client's own log, and "address" follows auth_endpoint.  But
        // client_auth_type is NOT one of them: sending client_auth_type
        // "insecure" leaves the client's config at "ssl", so the channel cannot
        // be talked out of TLS from this side, and running aoc_server --no-tls
        // does not help on its own.
        //
        // The channel then fails: server-side GRPC_TRACE shows the handshake
        // reaching TWFIN and stalling -- the client receives the self-signed
        // /CN=localhost certificate and closes without sending Finished, i.e.
        // it does not trust it, and reports IcsStatusCodeErrorFatal_NoConnection.
        //
        // Tried and ruled out:
        //   - advertising the PEM as a tag (client_key / root_cert /
        //     ssl_root_certs): at ~1.2 KB the reply stops reaching the client
        //     entirely, which is worse than the current state
        //   - GRPC_DEFAULT_SSL_ROOTS_FILE_PATH in the client's environment: no
        //     observable effect, and gRPC's own tracing produced no output
        //     either, so it is unclear the variable arrives at all
        //
        // RESOLVED 2026-09-07.  The client does trust a proper chain -- it just
        // has to come from the Windows root store, not from us.  Two earlier
        // conclusions in this file were wrong and are retracted:
        //
        //   - "the gRPC roots knobs are absent from the binary": they are
        //     present, lowercased (grpc_default_ssl_roots_file_path,
        //     grpc_not_use_system_ssl_roots).  Recent gRPC declares these as
        //     config vars and uppercases the env name at runtime.  The earlier
        //     search only looked for the uppercase spelling.
        //   - "the system certificate store is irrelevant here": the presence of
        //     grpc_not_use_system_ssl_roots says the opposite, and importing the
        //     emulator CA into the prefix root store is what actually fixed it.
        //
        // Working setup: generate the CA + server cert from certs/README.md, run
        // aoc_server with --tls-cert/--tls-key against them, and import ca.crt
        // into the prefix root store (scripts/setup_proton_prefix.sh).  The
        // client then reports IcsStatusCodeSuccess for the XClient session,
        // CheckGameVersion and GetWorlds.
        //
        // Still not ours to set: client_auth_type and client_key are ignored
        // from tags, and UICSConfig's XClient_* Config properties are overridden
        // by this tether reply -- both measured.  Only address,
        // grpc_metadata_magic_key/val and user_agent_prefix come from here.
        send_reply(session_, echo);  // server seq=0

        // ── seq=1: proper "reply_open_session" ────────────────────────────────
        // This is the packet the client is waiting for (AskWindow nextRecv=1).
        // Its receipt unlocks the tether state machine to send
        // request_game_client_connection_info (client seq=1).
        tether::wire::Message reply;
        reply.tags["message_type_name"]    = "reply_open_session";
        reply.tags["type"]                 = "reply_open_session";
        reply.tags["result"]               = "ok";
        reply.tags["auth_endpoint"]        = auth_endpoint;
        reply.tags["auth_token"]           = auth_token;
        reply.tags["refresh_token"]        = refresh_token;
        reply.tags["auth0_accesstoken"]    = auth0_token;
        reply.tags["user_agent_prefix"]    = "AOC/1.0";
        reply.tags["grpc_metadata_magic_key"] = "x-ics-auth";
        reply.tags["grpc_metadata_magic_val"] = "emulator-magic";

        // DIAGNOSTIC (AOC_TETHER_SKIP_REPLY=1 to skip this send).
        //
        // MEASURED 2026-09-07, twice.
        //
        // First run, while the XClient TLS handshake was still failing: skipping
        // seq=1 removed the client's "Received unexpected tether message" error
        // but XClient still ended in NoConnection.  That test proved nothing --
        // an experiment run behind an unrelated blocker cannot show a difference.
        //
        // Re-run after the TLS trust issue was fixed: skipping seq=1 again
        // removes the error, and the client still reaches GetWorlds and then
        // stops at world selection with
        //     LogAoC_UI  "Lobby cannot transition to state"
        //     LobbyState ELobbyUIState::Connected
        //     Function   ACCHUDBase::LobbyTransitionToState
        // present either way.  So the stray packet and the lobby state machine
        // are genuinely independent, and this stays a probe rather than a fix.
        // Do not flip the default without re-testing the AskWindow retry loop
        // the comment above describes.
        //
        // Against this client build the seq=0 echo is already consumed as the
        // session reply -- its log shows "Received request open session
        // message" followed immediately by Tether_SessionReplyCallback, and the
        // XClient config it derives (address, auth tokens) comes from the echo's
        // tags.  This second packet then arrives after the session is already
        // resolved and is logged as "Received unexpected tether message", in the
        // same millisecond as XClient_Connect, just before the stream dies with
        // IcsStatusCodeErrorFatal_NoConnection.  Worth measuring whether it is
        // the cause rather than assuming the comment above still holds.
        // AOC_TETHER_SKIP_REPLY, via dev_settings (config/dev_settings.h).
        // Cached on first read rather than re-read every call, same note as
        // AOC_TETHER_REPLY_DELAY_MS above.
        if (aoc::config::dev_settings::flag("AOC_TETHER_SKIP_REPLY")) {
            spdlog::warn("[Tether] AOC_TETHER_SKIP_REPLY=1 — not sending seq=1");
            return;
        }
        send_reply(session_, reply);  // server seq=1
}

void TetherServiceImpl::handle_close_session(const tether::wire::Message& /*req*/) {
        spdlog::info("[Tether] close_session: disconnecting");

        tether::wire::Message reply;
        reply.tags["message_type_name"] = "reply_close_session";
        reply.tags["type"]              = "reply_close_session";
        send_reply(session_, reply);

        session_.connected = false;
}

void TetherServiceImpl::handle_echo(const tether::wire::Message& req) {
        spdlog::debug("[Tether] echo request");

        tether::wire::Message reply;
        reply.tags              = req.tags;
        reply.data_string       = req.data_string;
        reply.data_bytes        = req.data_bytes;
        reply.tags["message_type_name"] = "reply_echo";
        reply.tags["type"]              = "reply_echo";

        send_reply(session_, reply);
}

void TetherServiceImpl::handle_connection_info(const tether::wire::Message& req) {
        const std::string port_s = std::to_string(ics_port_);
        spdlog::info("[Tether] connection_info: advertising ICS {}:{}", ics_host_, ics_port_);

        tether::wire::Message reply;
        reply.tags              = req.tags;        // echo correlation tags
        reply.data_string       = req.data_string;
        reply.data_bytes        = req.data_bytes;

        reply.tags["message_type_name"]  = "reply_game_client_connection_info";
        reply.tags["type"]               = "reply_game_client_connection_info";
        reply.tags["result"]             = "ok";

        // Provide endpoint under every known key name so the client finds it
        // regardless of which field it reads (different game builds may vary).
        reply.tags["ics_host"]           = ics_host_;
        reply.tags["ics_port"]           = port_s;
        reply.tags["ics_endpoint"]       = ics_host_ + ":" + port_s;
        reply.tags["ics_address"]        = ics_host_ + ":" + port_s;
        reply.tags["connection_address"] = ics_host_ + ":" + port_s;
        reply.tags["connection_host"]    = ics_host_;
        reply.tags["connection_port"]    = port_s;

        send_reply(session_, reply);
}
