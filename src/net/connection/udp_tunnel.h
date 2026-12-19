#pragma once
// The server end of the launcher's UDP tunnel: authenticated, encrypted datagrams between the launcher and
// the game port, carrying the game's own UDP datagrams unchanged inside. The retail client has no encryption
// handler (docs/WHAT-WE-CAN-DO-NOW.md, 3.2), so the launcher runs a loopback proxy and this is its far side.
//
// Wire v1, both directions (all integers little-endian):
//   off  len  field
//     0    1  version = 0xA1 (v1 = ChaCha20-Poly1305 + this layout; 0xA0-0xAF reserved; a plaintext UE datagram
//                starts 0x96, docs/session-state-2026-04-22.md:162, so the two cannot collide)
//     1    8  conn_id  (server-chosen, CSPRNG, never 0; a lookup key, not a secret)
//     9    8  counter  (per direction, starts at 1, +1 per datagram, never reused, 0 never sent)
//    17    n  ciphertext (n = 0 is a keepalive; n <= 1199)
//  17+n   16  Poly1305 tag
// AAD  = bytes 0..16 (the 17 header bytes).
// Nonce = iv_dir, bytes 4..11 XOR the counter (u64 LE), as TLS 1.3 does with its 12-byte IV.
// Keys: the launcher gets a 32-byte secret over the TLS-protected gRPC channel (PLAN 2.4).
//   PRK      = HKDF-Extract-SHA256(salt = "arise-udp-v1" || conn_id (u64 LE), IKM = secret)
//   key_c2s  = HKDF-Expand(PRK, "c2s key", 32)    iv_c2s = HKDF-Expand(PRK, "c2s iv", 12)
//   key_s2c  = HKDF-Expand(PRK, "s2c key", 32)    iv_s2c = HKDF-Expand(PRK, "s2c iv", 12)
// Overhead 33 bytes. The largest game datagram is 1028 bytes (ue5_primitives.h:110, outgoing_packet.h:115-124),
// so the largest outer one is 1061: under the 1280-byte IPv6 minimum MTU with room for 40 + 8 bytes of
// headers. Anything whose outer datagram would exceed kMaxOuter (1232) is dropped and counted.
//
// Interop vector (the Rust launcher's test must reproduce it; test_udp_tunnel_crypto asserts it on this side). The
// primitives are pinned by RFC 8439 2.8.2 and RFC 5869 A.1 in the same test, and the vector was computed
// independently with Python's `cryptography` package, not with this code.
//   secret   = 00 01 02 .. 1f (32 bytes)   conn_id = 0x0123456789abcdef   counter = 0x0102   direction c2s
//   plaintext = "arise interop vector" (20 bytes ASCII)
//   PRK      = efd66d528d57d6e6c9a384073a73a8779a0aac5643d5f31715c25998301a207d
//   c2s key  = 7db0f226132c758454cc05a4e19e4c6b5448f3d4e5d66bdf12eaa222f22f55ed   iv = 74792ea6c87e2b6e6dd52edb
//   s2c key  = 3ac0f29254e8ab3cd209a7df24e46c9866fed5deff86d6765891fc6e452e4cfa   iv = bc3845ac19fdd664baeb119e
//   outer datagram (53 bytes), hex:
//     a1 efcdab8967452301 0201000000000000 ab60366cb9e7debf09322637fd2538c0a4394be850b8c8e732325b292c4f282d
//     0b2c1a31
//     (version, conn_id LE, counter LE, then 20 ciphertext bytes and the 16-byte tag; the same bytes are
//     kInteropOuter in the test)
// The server-to-client twin: same secret and conn_id, counter = 0x0304, direction s2c (s2c key and iv above),
//   plaintext = "arise s2c vector" (16 bytes ASCII)
//   outer datagram (49 bytes), hex:
//     a1 efcdab8967452301 0403000000000000 c1d486325d0ce5d7eefd076a7a0e38ca
//     f3d929ba6332de92cca43841500fe2b3
//     (header, then 16 ciphertext bytes and the 16-byte tag; kInteropOuterS2c in the test). Computed with the
//     same Python script as the c2s one, which first reproduced the c2s bytes above exactly.
//
// UdpTunnels is the table and the crypto. The game socket uses it through net/connection/tunnel_io.h (GameServer's
// run_loop opens incoming datagrams, send_to_client_impl seals outgoing ones, reap_idle_connections expires tunnels);
// main.cpp owns the table and Tunnel/Open (features/tunnel/net/tunnel_service.h) fills it.

#include "platform/win_sock_compat.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aoc::net {

namespace udp_tunnel {

inline constexpr uint8_t kVersion = 0xA1;
inline constexpr size_t kHeaderSize = 17;    // version + conn_id + counter; also the AAD length
inline constexpr size_t kTagSize = 16;
inline constexpr size_t kOverhead = kHeaderSize + kTagSize;
inline constexpr size_t kMaxOuter = 1232;
inline constexpr size_t kMaxInner = kMaxOuter - kOverhead;  // 1199

struct DirectionKeys {
    uint8_t key[32];
    uint8_t iv[12];
};
struct Keys {
    DirectionKeys c2s;
    DirectionKeys s2c;
};

/// RFC 5869, HMAC-SHA256. `okm_len` <= 255 * 32.
void hkdf_sha256_extract(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len, uint8_t prk[32]);
void hkdf_sha256_expand(const uint8_t prk[32], const uint8_t* info, size_t info_len, uint8_t* okm, size_t okm_len);

/// The key schedule above.
Keys derive_keys(const uint8_t secret[32], uint64_t conn_id);

/// ChaCha20-Poly1305 (RFC 8439 2.8) over `data[0..n)` in place; writes the tag. The cipher is fetched once and
/// the EVP context is thread_local, so a call allocates nothing after the thread's first.
bool aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, uint8_t* data,
               size_t n, uint8_t tag[16]);
/// The inverse. False (and `data` garbage) if the tag does not verify.
bool aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, uint8_t* data,
               size_t n, const uint8_t tag[16]);

/// The nonce of datagram `counter`: `iv` with bytes 4..11 XORed with the counter, little-endian.
void make_nonce(const uint8_t iv[12], uint64_t counter, uint8_t nonce[12]);

/// Turns buf[kHeaderSize .. kHeaderSize+n) into a v1 datagram in place: writes the header before it and the tag
/// after it, and returns the datagram's length (kHeaderSize + n + kTagSize), or 0 if n > kMaxInner.
size_t seal_packet(uint8_t* buf, size_t n, const DirectionKeys& keys, uint64_t conn_id, uint64_t counter);

/// What a v1 datagram says before it is authenticated. False if it is too short, too long or not version 0xA1.
bool parse_header(const uint8_t* buf, size_t len, uint64_t& conn_id, uint64_t& counter);

/// Authenticates and decrypts a datagram in place (the plaintext ends up at buf[kHeaderSize..]); returns its
/// length n, or -1 if the tag does not verify. The header must already have passed parse_header.
long open_packet(uint8_t* buf, size_t len, const DirectionKeys& keys, uint64_t counter);

}  // namespace udp_tunnel

/// RFC 6479 anti-replay window of exactly 2048 counters: top-2047 .. top are accepted once, anything older is
/// too old. `check` and `commit` are separate so that a forged datagram, whose tag fails after `check`, never
/// moves the window. The ring is 33 words, not 32: a 2048-counter window that does not start on a word boundary
/// touches 33 words. Counter 0 is never sent and is pre-marked as seen. Not thread-safe.
class ReplayWindow {
public:
    enum class Verdict { Ok, Replayed, TooOld };
    static constexpr uint64_t kWindow = 2048;

    ReplayWindow() { reset(); }
    void reset();
    Verdict check(uint64_t counter) const;
    /// Marks `counter` seen (call it only after the datagram authenticated). True if it is the newest so far.
    bool commit(uint64_t counter);
    uint64_t top() const { return top_; }

private:
    static constexpr size_t kWords = kWindow / 64 + 1;
    uint64_t top_ = 0;
    uint64_t bits_[kWords];
};

class UdpTunnels {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr size_t kDefaultSlots = 4096;
    /// A tunnel with no authenticated client-to-server datagram for this long is closed (the launcher sends a
    /// keepalive every 15 s). The default of AOC_UDP_TUNNEL_IDLE_S. Five minutes, not one: the game host's uplink
    /// drops for ~79 s every night (#1675), and a tunnel forgotten then is never reopened by the launcher, so
    /// every later Play of that player failed. A longer life costs no memory (the slots are allocated up front) and
    /// no replay margin (the window counts counters, not seconds); docs/udp-tunnel.md section 4 weighs it.
    static constexpr std::chrono::seconds kDefaultIdleTimeout{300};
    /// Per-tunnel token bucket on AUTHENTICATED inbound datagrams; a client sends 30-34 per second
    /// (connection_teardown.h:107). Charged only after the AEAD opened: conn_id travels in clear, so charging
    /// forgeries would let anyone who sees it starve the real client.
    static constexpr double kRatePerSecond = 500;
    static constexpr double kRateBurst = 1000;
    /// The only thing done before authentication besides the header parse and one map lookup: a token bucket per
    /// source IP (kSourceBuckets of them, indexed by a salted hash, so a collision cannot be aimed at), meant to
    /// bound the AEAD work an unauthenticated sender can cause, not to police players. 5000 pps is 150 clients
    /// behind one NAT; at ~0.4 us per failed open it caps a source at ~2 ms of CPU per second. A forger who can
    /// spoof a victim's source address can still exhaust that address's bucket, as with any IP-keyed guard.
    static constexpr double kSourceRatePerSecond = 5000;
    static constexpr double kSourceBurst = 10000;
    static constexpr size_t kSourceBuckets = 4096;

    /// Every counter is relaxed; read them with .load().
    struct Stats {
        std::atomic<uint64_t> malformed{0};         ///< too short, too long or wrong version byte
        std::atomic<uint64_t> unknown_conn{0};      ///< conn_id no live tunnel has
        std::atomic<uint64_t> bad_tag{0};           ///< AEAD verification failed
        std::atomic<uint64_t> replayed{0};
        std::atomic<uint64_t> too_old{0};
        std::atomic<uint64_t> oversize{0};          ///< inbound or outbound datagram over kMaxOuter
        std::atomic<uint64_t> source_limited{0};    ///< dropped before authentication by the per-source guard
        std::atomic<uint64_t> rate_limited{0};      ///< authenticated, over the tunnel's own rate (counter consumed)
        std::atomic<uint64_t> plaintext_refused{0}; ///< for the game socket to count (require mode)
        std::atomic<uint64_t> stale_send{0};        ///< a send to a virtual address with no live tunnel
        std::atomic<uint64_t> keepalives{0};        ///< authenticated empty datagrams
    };

    /// What `open` hands the caller: everything the launcher needs, and the virtual address the game sees.
    struct Opened {
        uint64_t conn_id;
        std::array<uint8_t, 32> secret;
        sockaddr_in virtual_addr;
    };
    /// A decrypted datagram, in the buffer given to `open_in_place`.
    struct Inbound {
        uint8_t* data;
        size_t len;
        sockaddr_in virtual_addr;
    };

    /// `source_salt` keys the per-source guard's hash; 0 (the default) draws a random one. A test passes a fixed
    /// one so that two chosen addresses are known not to share a bucket.
    /// `idle_timeout` is what `expire` closes a silent tunnel after (main.cpp passes AOC_UDP_TUNNEL_IDLE_S).
    explicit UdpTunnels(size_t slots = kDefaultSlots, uint64_t source_salt = 0,
                        std::chrono::seconds idle_timeout = kDefaultIdleTimeout);

    /// A new tunnel for `account`, closing the account's previous one. Empty if every slot is taken.
    std::optional<Opened> open(std::string_view account, Clock::time_point now = Clock::now());

    /// 240.0.0.0/4: class E, never a real source address. The first octet is all `is_virtual` looks at.
    static bool is_virtual(const sockaddr_in& addr);

    /// The receive path, for ONE thread (the receive thread; the replay window and the buckets are not locked).
    /// Authenticates and decrypts `buf[0..len)` in place. Empty for every drop (counted in stats()) and for a
    /// keepalive; otherwise the inner datagram and the address the game keys the session by.
    std::optional<Inbound> open_in_place(uint8_t* buf, size_t len, const sockaddr_in& from,
                                         Clock::time_point now = Clock::now());

    /// Encrypts `data[0..len)` for the tunnel behind `virt` and sends it to that tunnel's current peer. Any
    /// thread. Returns the sendto result, or -1 if there is no live tunnel behind `virt` (its generation is
    /// stale), the tunnel has not heard from the launcher yet, or the datagram is too big.
    int seal_and_send(SOCKET sock, const uint8_t* data, size_t len, const sockaddr_in& virt);
    /// `seal_and_send` without the send: the outer datagram into `out` (kMaxOuter bytes), the tunnel's current peer
    /// into `to`. Returns the outer length, or -1 for the same refusals, counted the same way. Any thread; a caller
    /// that sends what it sealed later sends in the order it sealed (the counter is spent here, net/connection/udp_outbox.h).
    int seal(const uint8_t* data, size_t len, const sockaddr_in& virt, uint8_t* out, sockaddr_in& to);

    /// The account behind a virtual address (240.0.x.y, port = generation). Empty for any other address, a stale
    /// generation or a closed slot. Shared lock only; allocates nothing but the returned string.
    std::optional<std::string> account_of(const sockaddr_in& virt) const;

    /// The account's live tunnel, for a log line: seconds since its last authenticated client-to-server datagram
    /// (since its open if none came yet) and whether one ever came. Empty if the account has no live tunnel.
    /// Shared lock and a scan of the slots: meant for once per Play, not per datagram.
    struct Idle {
        std::chrono::seconds since;
        bool heard;
    };
    std::optional<Idle> idle_of(std::string_view account, Clock::time_point now = Clock::now()) const;

    /// Closes tunnels idle for the table's idle timeout. Returns how many. If `expired` is given, the virtual address of
    /// every tunnel closed (generation included) is appended to it. (Failed authentications never close a
    /// tunnel: Poly1305 makes forgery infeasible however many are tried, and conn_id is public.)
    size_t expire(Clock::time_point now = Clock::now(), std::vector<sockaddr_in>* expired = nullptr);

    const Stats& stats() const { return stats_; }
    /// The game socket's own count for a plaintext datagram it refused in require mode (the table never sees it).
    void count_plaintext_refused() { stats_.plaintext_refused.fetch_add(1, std::memory_order_relaxed); }
    size_t open_count() const;

private:
    struct Slot {
        uint64_t conn_id = 0;
        uint16_t generation = 0;
        std::string account;
        udp_tunnel::Keys keys{};
        std::atomic<uint64_t> tx_counter{0};
        ReplayWindow rx;
        std::atomic<uint64_t> peer{0};  // sin_addr.s_addr << 16 | sin_port, both as they sit in a sockaddr_in
        std::atomic<int64_t> last_rx_ns{0};
        double bucket_tokens = 0;
        Clock::time_point bucket_last{};
    };
    struct SourceBucket {
        double tokens = UdpTunnels::kSourceBurst;
        Clock::time_point last{};
    };

    sockaddr_in virtual_address(size_t slot, uint16_t generation) const;
    void close_slot(size_t index);  // unique lock held

    mutable std::shared_mutex mutex_;  // leaf lock: nothing is called with it held except crypto and sendto
    std::vector<Slot> slots_;  // a slot is in use exactly while its conn_id is not 0
    std::vector<SourceBucket> sources_;  // receive thread only
    uint64_t source_salt_;
    std::chrono::seconds idle_timeout_;
    std::unordered_map<uint64_t, size_t> by_conn_id_;
    Stats stats_;
};

}  // namespace aoc::net
