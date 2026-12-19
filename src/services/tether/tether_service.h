/// ============================================================================
/// TetherService — UDP ARQ Tether Protocol Implementation
/// ============================================================================
///
/// The Ashes of Creation launcher/game tether is a custom ARQ protocol over
/// UDP (NOT gRPC, NOT TCP). When the launcher spawns the game binary it passes:
///
///     game client -LauncherTetherPort=<port>
///
/// The game then:
///   1. Sends a Connect packet to 127.0.0.1:<port>
///   2. Exchanges TetherMessage protobufs over the ARQ channel
///   3. Receives the ICS gRPC endpoint (host:port) from the server
///   4. Connects to that endpoint for all subsequent gRPC services
///
/// ─── Wire Protocol ─────────────────────────────────────────────────────────
///
/// Every UDP packet begins with a 40-byte big-endian header:
///
///   Offset  Size  Field
///     0      4    magicNumber  = (APP_NUMBER<<16) | (version<<8) | messageId
///     4      4    sessionId
///     8      4    windowSize
///    12      2    fragmentNumber
///    14      2    dataLength
///    16      8    sequenceNumber        (int64, signed)
///    24      8    nextExpectedRecvSeq   (int64, signed)
///    32      8    timestampMsec         (int64, epoch ms)
///
/// APP_NUMBER = 42330
/// MessageId  1=Data  2=ACK  3=AskWindow  4=TellWindow  5=Connect
///
/// Connect payload (after 40-byte header, version >= 2):
///   int32BE  processorIdLen
///   bytes    processorId        (game sends "launcher-id-101")
///
/// Data payload (after 40-byte header):
///   TetherMessage protobuf (hand-rolled, see below)
///
/// ─── TetherMessage ─────────────────────────────────────────────────────────
///
/// A minimal hand-rolled protobuf (no gRPC framing, no libprotobuf):
///   field 1  map<string,string> tags      (repeated MapEntry sub-message)
///   field 2  string             data_string
///   field 3  bytes              data_bytes
///
/// The "message_type_name" tag drives dispatch:
///   request_open_session            → reply_open_session
///   request_close_session           → reply_close_session
///   request_echo                    → reply_echo
///   request_game_client_connection_info → reply_game_client_connection_info
/// ============================================================================

#pragma once

#include "platform/win_sock_compat.h"
#include "config/dev_settings.h"
#include <cstdlib>
#include <fstream>

#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <istream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// ============================================================================
// Namespace tether::proto — inline protobuf codec (no libprotobuf dependency)
// ============================================================================

namespace tether::proto {

/// Append a protobuf varint (wire type 0) to `out`.
void varint_encode(std::vector<uint8_t>& out, uint64_t v);

/// Decode a varint from buf[offset..], advancing offset. Returns 0 on error.
uint64_t varint_decode(const uint8_t* buf, size_t len, size_t& off);

/// Append a length-delimited string field (wire type 2).
void field_string(std::vector<uint8_t>& out, uint32_t fn, const std::string& s);

/// Append a length-delimited bytes field (wire type 2).
void field_bytes(std::vector<uint8_t>& out, uint32_t fn,
                 const std::vector<uint8_t>& b);

/// Append an embedded message field (wire type 2).
void field_message(std::vector<uint8_t>& out, uint32_t fn,
                   const std::vector<uint8_t>& m);

/// A single decoded proto field.
struct Field {
    uint32_t             field_number = 0;
    int                  wire_type    = 0;  // 0=varint 1=i64 2=len 5=i32
    uint64_t             varint_value = 0;
    std::vector<uint8_t> bytes_value;

    [[nodiscard]] std::string as_string() const {
        return {bytes_value.begin(), bytes_value.end()};
    }
};

/// Decode all proto fields from a buffer. Unknown wire types stop parsing.
std::vector<Field> decode(const uint8_t* buf, size_t len);

} // namespace tether::proto

// ============================================================================
// Namespace tether::wire — ARQ protocol types and header codec
// ============================================================================

namespace tether::wire {

inline constexpr uint32_t APP_NUMBER   = 42330;
inline constexpr size_t   HEADER_SIZE  = 40;

// ARQ message identifiers (low byte of magicNumber)
enum class MsgId : uint8_t {
    data        = 1,
    ack         = 2,
    ask_window  = 3,
    tell_window = 4,
    connect     = 5,
};

const char* msg_name(MsgId id) noexcept;

/// Decoded 40-byte packet header.
struct Header {
    uint32_t magic_number           = 0;
    uint32_t session_id             = 0;
    uint32_t window_size            = 0;
    uint16_t fragment_number        = 0;
    uint16_t data_length            = 0;
    int64_t  sequence_number        = 0;
    int64_t  next_expected_recv_seq = 0;
    int64_t  timestamp_msec         = 0;

    [[nodiscard]] uint8_t version()  const noexcept {
        return static_cast<uint8_t>((magic_number >> 8) & 0xFF);
    }
    [[nodiscard]] MsgId   msg_id()   const noexcept {
        return static_cast<MsgId>(magic_number & 0xFF);
    }
    [[nodiscard]] bool    is_valid() const noexcept {
        return (magic_number >> 16) == APP_NUMBER;
    }
};

// Big-endian read/write helpers (protocol is all big-endian)
inline void     w16(uint8_t* p, uint16_t v)  noexcept {
    p[0] = uint8_t(v >> 8); p[1] = uint8_t(v);
}
inline void     w32(uint8_t* p, uint32_t v)  noexcept {
    p[0]=uint8_t(v>>24); p[1]=uint8_t(v>>16); p[2]=uint8_t(v>>8); p[3]=uint8_t(v);
}
inline void     w64(uint8_t* p, int64_t v)   noexcept {
    const uint64_t u = static_cast<uint64_t>(v);
    for (int i = 0; i < 8; ++i) p[i] = uint8_t(u >> (56 - 8*i));
}
inline uint16_t r16(const uint8_t* p)        noexcept {
    return uint16_t(uint16_t(p[0]) << 8 | p[1]);
}
inline uint32_t r32(const uint8_t* p)        noexcept {
    return uint32_t(p[0])<<24 | uint32_t(p[1])<<16 | uint32_t(p[2])<<8 | p[3];
}
int64_t  r64(const uint8_t* p)        noexcept;

/// Encode a Header into a 40-byte vector.
std::vector<uint8_t> encode(const Header& h);

/// Decode a Header from raw bytes. Returns false if buffer is too short.
bool decode(const uint8_t* buf, size_t len, Header& out);

/// Application-level message (fields 1=tags, 2=data_string, 3=data_bytes).
struct Message {
    std::map<std::string, std::string> tags;
    std::string                        data_string;
    std::vector<uint8_t>               data_bytes;

    /// Encode to raw protobuf bytes (no gRPC framing).
    [[nodiscard]] std::vector<uint8_t> encode() const;

    /// Decode from raw protobuf bytes.
    static Message decode(const uint8_t* buf, size_t len);
};

} // namespace tether::wire

// ============================================================================
// Launcher session handoff (tether_server --session-stdin)
// ============================================================================
// The launcher writes ONE JSON line {"game_token":"...","username":"..."} to the tether's stdin
// (docs: launcher-accounts PLAN.md section 4.1). No file, no refresh token: the game gets the
// short-lived game token only.

namespace tether {

/// The identity the launcher handed over.
struct GameSession {
    std::string game_token;
    std::string username;
};

/// Longest session line the tether accepts, in bytes (a JWT-shaped token is a few hundred).
inline constexpr size_t MAX_SESSION_LINE = 8192;

/// Non-secret value sent as refresh_token / auth0_accesstoken in session mode: the launcher
/// owns refreshing, the game never holds a refresh token.
inline constexpr const char* LAUNCHER_MANAGED = "launcher-managed";

/// Parse one session line. nullopt for anything that is not an object with non-empty string
/// game_token and username (garbage, missing fields, wrong types).
std::optional<GameSession> parse_session_line(std::string_view line);

enum class LineStatus { line, too_long, eof };

/// Read one '\n'-terminated line (a trailing '\r' is dropped) of at most `max` bytes.
/// too_long: the line was longer; it is consumed up to its newline and `out` is cleared.
/// eof: the stream ended (a final unterminated line is returned as `line` first).
LineStatus read_bounded_line(std::istream& in, std::string& out, size_t max = MAX_SESSION_LINE);

/// The three secret-bearing tags of a reply_open_session.
struct OpenSessionTokens {
    std::string auth_token;
    std::string refresh_token;
    std::string auth0_accesstoken;
};

/// Which tokens open_session answers with. Without launcher_managed: today's fixed emulator
/// tokens (dev runtime). With it: the game token and the "launcher-managed" placeholders, or
/// nullopt while the launcher has not handed a session over yet (the caller replies result=error).
std::optional<OpenSessionTokens> open_session_tokens(bool launcher_managed, const GameSession* session);

/// Value of a tag for the debug log: tokens are reduced to their length.
std::string loggable_tag_value(const std::string& key, const std::string& value);

/// Whether a datagram's sender is on this machine (127.0.0.0/8). The client and the launcher reach the tether only
/// through 127.0.0.1:<LauncherTetherPort> (docs/tether-distribution.md); anything else is not theirs and is dropped.
inline bool is_loopback_peer(const sockaddr_in& peer) {
    return peer.sin_family == AF_INET && (ntohl(peer.sin_addr.s_addr) >> 24) == 127;
}

} // namespace tether

// ============================================================================
// ARQ Session state
// ============================================================================

struct TetherSession {
    uint32_t    session_id  = 0;
    int64_t     send_seq    = 0;   ///< next outgoing sequence number
    int64_t     recv_seq    = 0;   ///< last sequence number received from peer
    uint32_t    window_size = 64;  ///< peer's advertised receive window
    uint8_t     version     = 2;   ///< protocol version echoed from Connect
    sockaddr_in peer        = {};
    bool        connected            = false;
    bool        connection_info_pushed = false;  ///< true after proactive connection_info push

    /// Sent payloads retained for AskWindow retransmission.
    static constexpr size_t SENT_WINDOW = 16;
    struct SentPayload {
        int64_t sequence_number = -1;
        std::vector<uint8_t> payload;
    };
    SentPayload sent_payloads[SENT_WINDOW];

    void store_sent(int64_t seq, const std::vector<uint8_t>& payload);
    const std::vector<uint8_t>* get_sent(int64_t seq) const;
};

// ============================================================================
// TetherServiceImpl — main service class
// ============================================================================

class TetherServiceImpl {
public:
    TetherServiceImpl()  = default;
    ~TetherServiceImpl() { stop(); }

    TetherServiceImpl(const TetherServiceImpl&)            = delete;
    TetherServiceImpl& operator=(const TetherServiceImpl&) = delete;

    // ── Configuration ────────────────────────────────────────────────────────

    /// Set the ICS gRPC endpoint that will be advertised to the game client.
    /// Must be called before start().
    void set_ics_endpoint(std::string host, uint16_t port, bool use_tls = true);

    /// HTTPS endpoint advertised to the client for ICS / auth.
    ///
    /// Derived from the configured ICS endpoint (defaulting to "localhost" for
    /// loopback setups so a standard localhost or operator-domain TLS
    /// certificate matches without modifying /etc/hosts).
    std::string advertised_auth_endpoint() const;

    // ── Lifecycle ────────────────────────────────────────────────────────────

    /// Bind UDP socket and start the receive loop thread. Returns true on success.
    bool start(uint16_t port);

    /// Signal stop and join the receive thread.
    void stop();

    /// Session mode (--session-stdin): open_session hands out the launcher's game token instead
    /// of the fixed emulator tokens, and answers result=error until one arrives. Call before start().
    void require_launcher_session() { launcher_managed_ = true; }

    /// Store the launcher's session (any thread); replaces an earlier one.
    void set_game_session(tether::GameSession session);

    [[nodiscard]] bool     is_running() const noexcept { return running_.load(); }
    [[nodiscard]] uint16_t port()       const noexcept { return port_; }

private:
    // ── Timestamp helper ─────────────────────────────────────────────────────

    static int64_t now_msec() noexcept;

    // ── Formatting helpers ───────────────────────────────────────────────────

    static std::string peer_str(const sockaddr_in& p);

    static std::string hex_dump(const uint8_t* data, size_t len,
                                size_t max_bytes = 64);

    // ── Packet builders ───────────────────────────────────────────────────────

    static uint32_t build_magic(uint8_t ver, tether::wire::MsgId id) noexcept;

    // Connect response (mirrors the client's Connect back with our processorId)
    std::vector<uint8_t> pkt_connect_response(const TetherSession& s);

    // ACK packet
    std::vector<uint8_t> pkt_ack(const TetherSession& s);

    // TellWindow packet
    std::vector<uint8_t> pkt_tell_window(const TetherSession& s);

    // Data packet wrapping a TetherMessage payload
    std::vector<uint8_t> pkt_data(TetherSession& s,
                                  const std::vector<uint8_t>& payload);

    // ── Raw socket send ───────────────────────────────────────────────────────

    void send_raw(const std::vector<uint8_t>& pkt, const sockaddr_in& peer);

    /// Encode a TetherMessage reply and send it as a Data packet.
    void send_reply(TetherSession& s, const tether::wire::Message& msg) {
        send_raw(pkt_data(s, msg.encode()), s.peer);
    }

    // ── Receive loop ──────────────────────────────────────────────────────────

    void recv_loop();

    // ── Top-level packet dispatcher ───────────────────────────────────────────

    void dispatch(const uint8_t* buf, size_t len, const sockaddr_in& peer);

    // ── ARQ handlers ─────────────────────────────────────────────────────────

    void on_connect(const tether::wire::Header& hdr,
                    const uint8_t* payload, size_t plen,
                    const sockaddr_in& peer);

    void on_data(const tether::wire::Header& hdr,
                 const uint8_t* payload, size_t plen);

    // ── Application-level message handlers ───────────────────────────────────

    /// Game/launcher requests a session — reply with auth tokens and endpoints.
    ///
    /// Two-packet exchange (both sent immediately):
    ///   server seq=0  — echo of the request (message_type_name = "request_open_session")
    ///                   with auth tokens embedded.  Client ACKs this but waits for seq=1.
    ///   server seq=1  — proper "reply_open_session" response.  Without this second packet
    ///                   the client enters a permanent AskWindow retry loop (every 10 s)
    ///                   and eventually disconnects with TimeoutTetherRequest (~6 min).
    void handle_open_session(const tether::wire::Message& req);

    /// Game/launcher is closing — acknowledge and disconnect.
    void handle_close_session(const tether::wire::Message& /*req*/);

    /// Echo request — return all tags unchanged.
    void handle_echo(const tether::wire::Message& req);

    /// Game requests ICS gRPC connection info — return host:port from config.
    void handle_connection_info(const tether::wire::Message& req);

    // ── Members ───────────────────────────────────────────────────────────────

    SOCKET             socket_  = INVALID_SOCKET;
    uint16_t           port_    = 0;
    std::atomic<bool>  running_ = false;
    std::thread        thread_;

    TetherSession      session_;       ///< Current ARQ session (single-client)

    bool                         launcher_managed_ = false;
    std::mutex                   game_session_mu_;   ///< stdin reader thread vs service thread
    std::optional<tether::GameSession> game_session_;

    // ICS gRPC endpoint advertised to the game via connection_info reply
    std::string        ics_host_ = "127.0.0.1";
    uint16_t           ics_port_ = 443;
    bool               ics_use_tls_ = true;
};
