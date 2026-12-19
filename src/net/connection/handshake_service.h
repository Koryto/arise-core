#pragma once
// ============================================================================
//  handshake_service.h — four packets, and then there is a connection.
//
//  UE5's stateless connect: the client says Initial, the server answers
//  Challenge with a cookie it signed, the client returns it as Response, and
//  the server checks the signature and answers Ack.
//
//  Stateless is the point, and here it is kept. An Initial costs the server
//  no memory and touches no connection: it is looked up against the entry
//  tickets XClient hands out at PlayReply (net/connection/entry_tickets.h),
//  and only a datagram that carries a ticket issued for that character gets
//  a Challenge. The cookie is HMAC-SHA1(secret, timestamp || address ||
//  CharID || token), so the Response proves the sender received our
//  Challenge at that address and still names the same ticket. Only then --
//  cookie valid, timestamp fresh, ticket redeemed -- is a connection record
//  opened, and the character in it is the ticket's, not whatever the client
//  claimed. Until that moment a forged Initial from a victim's address
//  cannot tear the victim's session down, which it once could (the restart
//  ran when the Initial arrived).
//
//  The Intrepid extension (94 bytes: custom field, CharID, token, spawn
//  position) is derived from the secret too, so the Ack reproduces the
//  Challenge's block without having kept it (net/ue5_handshake.h).
//
//  After the Ack the connection is a game's, not a handshake's, so the three
//  things that happen at those edges are asked of the host rather than done
//  here: what the previous connection under this key held, what a finished
//  connection should tell the rest of the server, and how to put bytes on a
//  socket. That is the whole of what this class needs from the outside.
// ============================================================================

#include "net/connection/client_state.h"
#include "net/connection/entry_tickets.h"
#include "net/replay_data.h"
#include "net/connection/sc_packet_prefix.h"
#include "net/connection/ue5_handshake.h"
#include "protocol/wire/ue5_primitives.h"
#include "util/proxy_logger.h"
#include "util/secure_random.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::net {

/// "a.b.c.d:port" into a caller's buffer, byte for byte what GameServer::addr_key makes (the connection
/// table's key and the cookie's address), without allocating.
inline size_t format_endpoint(const sockaddr_in& a, char (&out)[24]) {
    const uint8_t* ip = reinterpret_cast<const uint8_t*>(&a.sin_addr);  // network order
    const int n = std::snprintf(out, sizeof(out), "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3],
                                static_cast<unsigned>(ntohs(a.sin_port)));
    return n < 0 ? 0 : static_cast<size_t>(n);
}

/// Whether the n-th event of a kind is worth a log line: the first twenty, then every thousandth (the shape
/// send_to_client_impl uses for its oversize datagrams). A flood is counted, not written out.
inline bool log_this_one(uint64_t n) { return n <= 20 || n % 1000 == 0; }

/// What stands in front of the handshake's crypto (PLAN 1.4): a token bucket per source address, and one for the
/// Challenges the server as a whole will sign. Both are plain arrays, allocated once: no lock, no allocation per
/// datagram. For ONE thread, the receive thread. `now` is the server's own clock in seconds.
///
/// Per source: 10 handshake datagrams a second, a burst of 20 (a client that logs in sends an Initial and a
/// Response, and retries a few times). The buckets are indexed by a salted hash of the address, so which
/// addresses share one cannot be aimed at; sharing only makes the limit stricter. A forged source address can
/// still spend the real owner's bucket for as long as it floods, which is the price of keying on an address
/// nobody has proven yet; the flood is bounded by the second budget and by the ticket check, which gives
/// nothing back.
/// ponytail: these 4096 buckets are the whole pre-auth budget: about 41k forged-source packets a second saturate
/// them (10 a second each) and starve real clients that hash to the same buckets. Upgrade: reserve buckets for
/// sources with a verified Response or a live record.
///
/// Globally: 2000 Challenges a second (and burst), the most HMAC-and-send work an attacker holding valid
/// tickets can make the server do.
class HandshakeLimiter {
public:
    static constexpr size_t kBuckets = 4096;
    static constexpr double kSourceRate = 10, kSourceBurst = 20;
    static constexpr double kChallengeRate = 2000, kChallengeBurst = 2000;

    /// `salt` 0 (the default, and what every caller passes) draws a random one from the OS CSPRNG; the parameter
    /// is there so a fixed salt can be given, which keeps which addresses share a bucket reproducible.
    explicit HandshakeLimiter(uint64_t salt = 0) : sources_(kBuckets), salt_(salt) {
        if (salt_ == 0) aoc::util::secure_random(reinterpret_cast<uint8_t*>(&salt_), sizeof(salt_));
    }

    /// May a datagram from this address (as it sits in a sockaddr_in, network order) be looked at?
    bool allow_source(uint32_t address, double now) {
        const uint64_t mixed = (static_cast<uint64_t>(address) ^ salt_) * 0x9E3779B97F4A7C15ull;
        return take(sources_[(mixed >> 32) % sources_.size()], kSourceRate, kSourceBurst, now);
    }
    /// May one more Challenge be signed and sent?
    bool allow_challenge(double now) { return take(challenges_, kChallengeRate, kChallengeBurst, now); }

private:
    struct Bucket {
        double tokens = kSourceBurst;
        double last = 0;
    };
    static bool take(Bucket& bucket, double rate, double burst, double now) {
        const double elapsed = now - bucket.last;
        if (elapsed > 0) {
            bucket.tokens = std::min(burst, bucket.tokens + elapsed * rate);
            bucket.last = now;
        }
        if (bucket.tokens < 1) return false;
        bucket.tokens -= 1;
        return true;
    }
    std::vector<Bucket> sources_;
    Bucket challenges_{kChallengeBurst, 0};
    uint64_t salt_;
};

class HandshakeService {
public:
    /// The three edges where a handshake touches the rest of the server.
    struct Host {
        virtual ~Host() = default;
        /// A connection is starting over under a key that may already be in
        /// use: drop whatever the previous one held. Called with `client_mu_`
        /// held and the key's record open; it must leave the record in the
        /// table, because the caller goes on writing to it.
        virtual void on_connection_restarting(const std::string& key) = 0;
        /// Whether `char_id` is currently held in the world by a combat-logout linger (#1907) and must not be
        /// superseded by a reconnect yet. Called with `client_mu_` held before `tickets_.redeem`, so a refused
        /// reconnect does not spend the entry ticket.
        virtual bool character_logout_lingering(const std::string& /*key*/, std::string_view /*char_id*/) {
            return false;
        }
        /// A ticket was redeemed for the first time: `key` is about to open a connection for `char_id`. Called with
        /// `client_mu_` held, before the key's record is opened, so the host can let go of every other connection
        /// that still holds the character (a second login under a new port). Not called on a resent Response.
        virtual void on_character_redeemed(const std::string& /*key*/, const std::string& /*char_id*/) {}
        /// The Ack has gone out and the client is connected.
        virtual void on_connection_established(const std::string& key) = 0;
        /// Seconds since the server started, which is what a cookie's
        /// timestamp is measured in.
        virtual double elapsed_seconds() const = 0;
        virtual int send(const uint8_t* data, size_t len, const sockaddr_in& to) = 0;
        /// The account a datagram's source claims, or nullopt for none. A plaintext source makes NO claim: it
        /// proves nothing about an account, so the ticket's account is not compared (nullopt). The credential is
        /// the ticket itself: 128 random bits, single use, 120 s TTL, bound to the character and, through the
        /// cookie, to the source address. (Comparing against a fixed "local" would refuse every real account's
        /// ticket.) In a plaintext mode a sniffed ticket is therefore usable within its TTL; docs/udp-tunnel.md.
        /// A virtual address (240.0.x.y, PLAN 2.5) claims its tunnel's account (a different ticket account is
        /// EntryTickets::Check::WrongAccount), or "" when no tunnel is live behind it, which no ticket carries
        /// (also WrongAccount). A plaintext source returns nullopt, so the refusal path stays allocation-free.
        virtual std::optional<std::string> account_of(const sockaddr_in&) { return std::nullopt; }
    };

    /// How a handshake datagram ended; every counter is relaxed.
    struct Stats {
        std::atomic<uint64_t> rate_limited{0};       ///< dropped by the per-source limiter, before any parsing
        std::atomic<uint64_t> malformed{0};          ///< handshake bit set, but not a handshake packet
        std::atomic<uint64_t> unexpected_type{0};    ///< a handshake type a client does not send us
        std::atomic<uint64_t> challenge_budget{0};   ///< a valid Initial, but the server's Challenge budget was spent
        std::atomic<uint64_t> initial_refused{0};    ///< no extension, or no valid ticket for it: no reply
        /// initial_refused for a ticket-less Initial, by what is wrong with the ticket (EntryTickets::Check, indexed
        /// by its value; Ok and Throttled never land here). An Initial with no extension at all is in
        /// initial_refused only.
        std::array<std::atomic<uint64_t>, 7> initial_by_verdict{};
        std::atomic<uint64_t> ticket_throttled{0};   ///< a valid ticket whose own Challenge allowance is spent
        std::atomic<uint64_t> challenges_sent{0};
        std::atomic<uint64_t> response_stale{0};     ///< timestamp outside [now - 15 s, now]
        std::atomic<uint64_t> response_malformed{0}; ///< no echoed extension
        std::atomic<uint64_t> response_bad_cookie{0};
        std::atomic<uint64_t> response_bad_ticket{0};
        std::atomic<uint64_t> acks_sent{0};          ///< a connection was opened
        std::atomic<uint64_t> acks_resent{0};        ///< a repeated Response: the same Ack again
        std::atomic<uint64_t> response_replayed{0};  ///< a repeat of a redeemed Response with no record of that ticket: dropped

        /// Everything that was turned away, for the periodic summary line.
        uint64_t turned_away() const {
            return rate_limited + malformed + unexpected_type + challenge_budget + initial_refused + ticket_throttled + response_stale +
                   response_malformed + response_bad_cookie + response_bad_ticket + response_replayed;
        }
    };

    /// A Response older than this (by its cookie's timestamp) is refused.
    static constexpr double kCookieLifetimeSeconds = 15.0;
    /// Where retail's server puts a new character: Lyneth, from the MITM capture.
    static constexpr double kSpawnX = -777664.5, kSpawnY = 616578.7, kSpawnZ = 15952.0;

    /// `client_mu_` is the server's own lock, taken by this class only to open or find a connection record.
    /// `replay_data` is read for one field, the captured initial sequence, and may be empty. `tickets` is the
    /// table XClient issues into.
    HandshakeService(ClientTable& clients, std::mutex& client_mu,
                     const std::unique_ptr<ReplayData>& replay_data, Host& host, EntryTickets& tickets)
        : clients_(clients), client_mu_(client_mu), replay_data_(replay_data), host_(host), tickets_(tickets) {
        aoc::util::secure_random(hmac_secret_.data(), hmac_secret_.size());
    }

    const Stats& stats() const { return stats_; }

    /// A datagram with the handshake bit set, from a source nobody has vouched for. Cheapest first: the
    /// per-source limiter, then the allocation-free parse, then the ticket lookup (inside handle_initial), and
    /// only then crypto and a reply. Call from the receive thread. Every way out is a count, and a rate-limited
    /// log line (the first twenty of each kind, then every thousandth), never a token or a datagram dump.
    void handle_datagram(const uint8_t* data, size_t len, const sockaddr_in& client_addr) {
        if (!limiter_.allow_source(client_addr.sin_addr.s_addr, host_.elapsed_seconds())) {
            reject(stats_.rate_limited, "rate limited", client_addr);
            return;
        }
        ue5_hs::HandshakePacket pkt;
        if (!ue5_hs::parse(data, len, pkt, /*with_strings=*/false) || !pkt.is_handshake) {
            reject(stats_.malformed, "malformed", client_addr);
            return;
        }
        spdlog::debug("[Handshake] type {} count {} netVer 0x{:08x} ({}B)", pkt.packet_type, pkt.sent_count,
                      pkt.network_version, len);
        switch (pkt.packet_type) {
        case ue5_hs::Initial:
            handle_initial(pkt, client_addr);
            break;
        case ue5_hs::Response:
            handle_response(data, len, pkt, client_addr);
            break;
        default:
            reject(stats_.unexpected_type, "unexpected type", client_addr);
            break;
        }
    }

    /// The cookie for a Challenge: HMAC-SHA1(secret, timestamp || address || CharID || token), 20 bytes (UE5's
    /// StatelessConnectHandlerComponent signs timestamp || address; the extension's two GUIDs are added so the
    /// Response is bound to the ticket). In replay mode its first two bytes are the captured initial sequence
    /// (UE5/AoC reads the client's and server's initial packet sequences from cookie[0..1] and cookie[2..3]), so a
    /// replayed session's channels start where the capture's did; the same patch is made when verifying, so the
    /// cookie stays checkable.
    void make_cookie(double timestamp, std::string_view address, const uint8_t* char_id_raw,
                     const uint8_t* token_raw, uint8_t* out_cookie) const {
        uint8_t input[8 + 32 + 16 + 16];
        size_t pos = 0;
        std::memcpy(input + pos, &timestamp, 8); pos += 8;
        const size_t addr_len = std::min(address.size(), size_t(32));
        std::memcpy(input + pos, address.data(), addr_len); pos += addr_len;
        std::memcpy(input + pos, char_id_raw, 16); pos += 16;
        std::memcpy(input + pos, token_raw, 16); pos += 16;
        unsigned int hmac_len = ue5_hs::COOKIE_SIZE;
        HMAC(EVP_sha1(), hmac_secret_.data(), static_cast<int>(hmac_secret_.size()), input, pos, out_cookie,
             &hmac_len);
        // Fix #36b: in replay mode UE5/AoC reads InitialPacketSequence from cookie[0:2] of the Challenge/Ack, and
        // the captured session's channels were opened at that sequence.
        if (replay_data_) {
            const uint16_t target_seq = replay_data_->initial_seq;
            std::memcpy(out_cookie, &target_seq, 2);
        }
    }

    /// The 38 bytes of "random" server data in the extension: HMAC-SHA512(secret, "ext" || timestamp || address).
    /// Deterministic, so the Ack carries the Challenge's block (and its custom field) without anything stored.
    void make_server_data(double timestamp, std::string_view address, uint8_t out[38]) const {
        uint8_t input[3 + 8 + 32];
        size_t pos = 0;
        std::memcpy(input + pos, "ext", 3); pos += 3;
        std::memcpy(input + pos, &timestamp, 8); pos += 8;
        const size_t addr_len = std::min(address.size(), size_t(32));
        std::memcpy(input + pos, address.data(), addr_len); pos += addr_len;
        uint8_t digest[64];
        unsigned int length = sizeof(digest);
        HMAC(EVP_sha512(), hmac_secret_.data(), static_cast<int>(hmac_secret_.size()), input, pos, digest, &length);
        std::memcpy(out, digest, 38);
    }

    /// An Initial. Keeps nothing and takes no lock: a datagram that does not name a live ticket for its own
    /// character gets no answer at all (no amplification, no record), and one that does gets a Challenge. The
    /// refusal path allocates nothing; only the rate-limited log line (reject) does.
    static EntryTickets::AccountClaim claim_view(const std::optional<std::string>& claim) {
        return claim ? EntryTickets::AccountClaim(std::string_view(*claim)) : std::nullopt;
    }
    void handle_initial(const ue5_hs::HandshakePacket& pkt, const sockaddr_in& client_addr) {
        if (!pkt.has_custom_ext) { reject(stats_.initial_refused, "Initial without a ticket", client_addr); return; }
        EntryTickets::Token token;
        std::memcpy(token.data(), pkt.token_raw, token.size());
        char char_id[33];
        ue5_hs::guid_hex(pkt.char_id_raw, char_id);
        // The ticket's own Challenge allowance is charged here (EntryTickets::challenge), so one ticket sent from
        // many forged sources cannot take the server's whole budget below.
        const auto claim = host_.account_of(client_addr);
        const auto verdict = tickets_.challenge(token, std::string_view(char_id, 32), claim_view(claim));
        if (verdict == EntryTickets::Check::Throttled) {
            reject(stats_.ticket_throttled, "Initial over its ticket's Challenge allowance", client_addr);
            return;
        }
        if (verdict != EntryTickets::Check::Ok) {
            // The verdict names what is wrong with the ticket (Unknown, Expired, ...), never the ticket itself.
            stats_.initial_by_verdict[static_cast<size_t>(verdict)].fetch_add(1, std::memory_order_relaxed);
            reject(stats_.initial_refused, "Initial without a valid ticket", client_addr, aoc::net::check_name(verdict));
            return;
        }
        if (!limiter_.allow_challenge(host_.elapsed_seconds())) {
            reject(stats_.challenge_budget, "Challenge budget spent", client_addr);
            return;
        }

        char key_buf[24];
        const std::string_view key(key_buf, format_endpoint(client_addr, key_buf));
        const double timestamp = host_.elapsed_seconds();
        uint8_t cookie[ue5_hs::COOKIE_SIZE];
        make_cookie(timestamp, key, pkt.char_id_raw, pkt.token_raw, cookie);
        uint8_t server_data[38];
        make_server_data(timestamp, key, server_data);
        ue5_hs::IntrepidExtData ext;
        ext.generate(pkt.char_id_raw, pkt.token_raw, kSpawnX, kSpawnY, kSpawnZ, server_data);

        // The Challenge echoes the Initial's own header fields (magic, session, client id, versions, network
        // version and features): `pkt` is the template. Retail's counts are 1 for the Challenge and 2 for the Ack.
        // ponytail: 153 B on the wire although retail's Challenge is 147 B (P6 open, protocol notes; the
        // client takes ours). Upgrade: trail_pad=9 after the live probe.
        uint8_t buf[512];
        const size_t pkt_len = ue5_hs::build(buf, sizeof(buf), pkt, ue5_hs::Challenge, /*sent_count=*/1,
                                             /*secret_id=*/1, timestamp, cookie, &ext, /*trail_pad=*/15);
        stats_.challenges_sent.fetch_add(1, std::memory_order_relaxed);
        spdlog::debug("[Handshake] >> Challenge to {} ({}B, ts={:.6f})", key, pkt_len, timestamp);
        if (host_.send(buf, pkt_len, client_addr) <= 0)
            spdlog::error("[GameServer]    Send Challenge FAILED");
    }

    /// A Response. Nothing of the connection exists until it proves itself: the timestamp is fresh, the cookie is
    /// the one we would have signed for this address and this CharID and token (read from the extension the
    /// Response echoes at byte 43, protocol notes), and the ticket redeems for this address. Only the
    /// FIRST redeem of a ticket takes `client_mu_` to open (or restart) a record. A repeat is the client resending
    /// when the record is still the one that ticket opened: it gets the Ack again and nothing restarts. Any other
    /// repeat is a replay and is dropped silently, counted in response_replayed.
    void handle_response(const uint8_t* data, size_t len, const ue5_hs::HandshakePacket& pkt,
                         const sockaddr_in& client_addr) {
        const double now = host_.elapsed_seconds();
        const double timestamp = pkt.timestamp;
        // Written so that NaN fails it.
        if (!(timestamp <= now && timestamp >= now - kCookieLifetimeSeconds)) {
            reject(stats_.response_stale, "Response out of its time window", client_addr);
            return;
        }
        uint8_t echoed[ue5_hs::INTREPID_EXT_SIZE];
        if (!ue5_hs::parse_echoed_ext(data, len, echoed)) {
            reject(stats_.response_malformed, "Response without its extension", client_addr);
            return;
        }
        const uint8_t* char_id_raw = echoed + ue5_hs::EXT_CHAR_ID;
        const uint8_t* token_raw = echoed + ue5_hs::EXT_TOKEN;

        char key_buf[24];
        const std::string_view key(key_buf, format_endpoint(client_addr, key_buf));
        uint8_t cookie[ue5_hs::COOKIE_SIZE];
        make_cookie(timestamp, key, char_id_raw, token_raw, cookie);
        if (CRYPTO_memcmp(pkt.cookie, cookie, ue5_hs::COOKIE_SIZE) != 0) {
            reject(stats_.response_bad_cookie, "Response with a wrong cookie", client_addr);
            return;
        }

        EntryTickets::Token token;
        std::memcpy(token.data(), token_raw, token.size());
        char char_id_hex[33];
        ue5_hs::guid_hex(char_id_raw, char_id_hex);
        uint64_t serial = 0;
        std::string ticket_char_id, ticket_account;
        bool first_redeem = false;
        const auto claim = host_.account_of(client_addr);

        // Everything the Ack and the connection need is derived from what the cookie bound.
        uint8_t server_data[38];
        make_server_data(timestamp, key, server_data);
        ue5_hs::IntrepidExtData ext;
        ext.generate(char_id_raw, token_raw, kSpawnX, kSpawnY, kSpawnZ, server_data);

        // Derive initial sequences from cookie bytes: UE5/AoC reads two uint16 from cookie[0..1] (server) and
        // cookie[2..3] (client), not two int32 from [0..3] and [4..7]. Evidence: cookie ef 95 7f ca ->
        // uint16 LE [0..1]=0x95EF -> 5615, [2..3]=0xCA7F -> 2687, matching the client's first Seq=2687. In
        // replay mode make_cookie has put the captured initial_seq into [0..1] (Fix #36: UE5/AoC initialises
        // InReliable[ch] for ALL channels to initial_server_seq & 0xFFF, so a different base queues every
        // open bunch of the replay as out of order).
        uint16_t raw_server_seq = 0, raw_client_seq = 0;
        std::memcpy(&raw_server_seq, cookie, 2);
        std::memcpy(&raw_client_seq, cookie + 2, 2);

        const std::string key_string(key);
        {
            std::lock_guard<std::mutex> lk(client_mu_);
            // AUTH-02: the reap revokes tickets and removes connections under this same lock. Redeeming before it
            // could spend a ticket, wait through the ban's reap, then open a new connection after the notice was gone.
            // Lock order here and in the reap is client_mu_ -> EntryTickets' mutex; issuance takes only the latter.
            if (host_.character_logout_lingering(key_string, std::string_view(char_id_hex, 32))) {
                spdlog::info("[Handshake] Response from {} deferred: character {} is still lingering in combat logout",
                             key_string, char_id_hex);
                return;
            }
            if (tickets_.redeem(token, std::string_view(char_id_hex, 32), claim_view(claim), key, &serial, EntryTickets::Clock::now(),
                                &ticket_char_id, &first_redeem, &ticket_account) != EntryTickets::Check::Ok) {
                reject(stats_.response_bad_ticket, "Response whose ticket does not redeem", client_addr);
                return;
            }
            const ClientState* existing = clients_.find(key_string);
            if (!first_redeem) {
                // The ticket was spent before. Only a lost Ack explains that, and then the record of this very
                // ticket is here: resend. A Response saved and replayed inside its 15 s window looks the same, but
                // by then the key has no record, or one for a newer ticket (a relog), and it must neither
                // restart that session nor open a ghost one.
                if (existing && existing->ticket_serial == serial) {
                    send_ack(pkt, cookie, ext, client_addr, key, /*resend=*/true);
                    stats_.acks_resent.fetch_add(1, std::memory_order_relaxed);
                } else {
                    reject(stats_.response_replayed, "Response replayed for a ticket already spent", client_addr);
                }
                return;
            }

            host_.on_character_redeemed(key_string, ticket_char_id);
            auto& cs = clients_.open(key_string);
            // Whatever the previous connection under this key held is gone -- its character, and anything bound
            // to that character. Asked before `init_from`, which overwrites the character id the record still
            // carries from that connection, and which the teardown needs to know whose last position it is
            // writing. The host must not erase the record here: `cs` is held across the call.
            host_.on_connection_restarting(key_string);

            // The record's header fields are the Response's (the client repeats the Initial's); its character
            // is the ticket's, not a claim.
            ue5_hs::HandshakePacket opened = pkt;
            opened.has_custom_ext = true;
            opened.char_id = ticket_char_id;
            cs.addr = client_addr;
            cs.init_from(opened);
            cs.account = std::move(ticket_account);
            cs.last_activity = std::chrono::steady_clock::now();
            cs.ticket_serial = serial;

            cs.phase = ClientState::HANDSHAKE_COMPLETE;
            const int16_t server_seq = static_cast<int16_t>(raw_server_seq & ClientState::SEQ_MASK);
            const int16_t client_seq = static_cast<int16_t>(raw_client_seq & ClientState::SEQ_MASK);
            cs.init_sequences(server_seq, client_seq);
            // The custom field of every packet after this one, both directions, is the extension's first 6 bytes
            // (probe P3: 26 880 C>S and 30 053 S>C retail packets, protocol notes). Set after init_sequences, which clears it.
            std::memcpy(cs.custom_field, ext.data + ue5_hs::EXT_CUSTOM_FIELD, ClientState::CUSTOM_FIELD_BYTES);
            cs.custom_field_captured = true;

            // Session F: register this client with LiveWorld so its SessionRegistry + VisibilityManager know
            // about the new connection. No-op if --enable-live-world is off.
            host_.on_connection_established(key_string);

            send_ack(pkt, cookie, ext, client_addr, key, /*resend=*/false);
            stats_.acks_sent.fetch_add(1, std::memory_order_relaxed);
            spdlog::debug("[Handshake]   ServerSeq={} ClientSeq={} (raw: 0x{:04x} / 0x{:04x})",
                          server_seq, client_seq, raw_server_seq, raw_client_seq);
            spdlog::info("[GameServer] CLIENT CONNECTED {} char_id={} ticket #{}", key, cs.char_id, serial);
        }
    }

private:
    /// One more datagram turned away for `why`: counted, and logged for the first twenty of its kind and every
    /// thousandth after.
    /// `detail`, if any, is a verdict word (check_name), never a token or ticket byte. Only the logged ones
    /// allocate (spdlog); the silent path does not.
    void reject(std::atomic<uint64_t>& counter, const char* why, const sockaddr_in& from, const char* detail = nullptr) {
        const uint64_t n = counter.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!log_this_one(n)) return;
        char key[24];
        format_endpoint(from, key);
        if (detail)
            spdlog::info("[Handshake] {} ({}) from {} ({} such)", why, detail, key, n);
        else
            spdlog::info("[Handshake] {} from {} ({} such)", why, key, n);
    }

    /// The Ack: the Challenge's cookie and extension again, timestamp -1.0 (= handshake complete), count 2, and
    /// nine bytes of trailing padding (retail's Ack is 147 B).
    void send_ack(const ue5_hs::HandshakePacket& header, const uint8_t* cookie,
                  const ue5_hs::IntrepidExtData& ext, const sockaddr_in& to, std::string_view key, bool resend) {
        uint8_t buf[512];
        const size_t pkt_len = ue5_hs::build(buf, sizeof(buf), header, ue5_hs::Ack, /*sent_count=*/2,
                                             /*secret_id=*/1, /*timestamp=*/-1.0, cookie, &ext, /*trail_pad=*/9);
        spdlog::debug("[Handshake] >> Ack to {} ({}B){}", key, pkt_len, resend ? " (a repeated Response)" : "");
        if (host_.send(buf, pkt_len, to) <= 0)
            spdlog::error("[GameServer]    Send Ack FAILED");
    }

public:
    /// Send an NMT message on the control channel inside a proper data packet.
    /// is_channel_open: if true, sends ctrl=0 (channel already open).
    ///                  if false, sends ctrl=1/open=1 to open the channel first.
    void send_nmt(ClientState& cs, const sockaddr_in& client_addr,
                  const std::string& key, uint8_t nmt_type,
                  const uint8_t* nmt_payload, size_t nmt_payload_bytes,
                  const char* desc, bool is_channel_open = false) {
        uint8_t buf[2048] = {};
        size_t off = 0;

        // -- Packet prefix (outer + notify + history + custom field) ----
        write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);

        // PacketInfo (bHasPacketInfoPayload = 1 always for AoC)
        ue5::write_bits(buf, sizeof(buf), off, 1,    1);  // bHasPacketInfoPayload
        ue5::write_bits(buf, sizeof(buf), off, 1023, 10); // JitterClockTimeMS
        ue5::write_bits(buf, sizeof(buf), off, 0,    1);  // bHasServerFrameTime

        uint8_t bunch_buf[2048] = {};
        size_t bunch_off = 0;
        if (!is_channel_open) {
            // First NMT — open the control channel
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 1, 1);  // bControl = 1
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 1, 1);  // bOpen = 1
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bClose = 0
        } else {
            // Channel already open — subsequent reliable NMT messages
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bControl = 0 (open/close not written)
        }
        // NMT uses C>S-compatible format: bIsReplicationPaused always present,
        // 10-bit ChSequence, bHardcoded+ChName, 13-bit BunchDataBits.
        // This is different from the S>C replication format (10-bit ChSeq, 14-bit dBits)
        // but it matches what the client expects for NMT on channel 0.
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bIsReplicationPaused = 0
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 1, 1);  // bReliable = 1
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0x00, 8); // ChIndex=0 (SerializeIntPacked)
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bHasPackageMapExports
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bHasMustBeMappedGUIDs
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0, 1);  // bPartial
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, cs.reliable_seq & 0x3FF, 10); // ChSequence (10-bit NMT)

        // ChName — UE5 reads ChName when (bReliable || bOpen) for NMT bunches.
        {
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 1, 1);    // bHardcoded = true
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0xFF, 8);  // packed byte 1: 127 data + continue
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, 0x02, 8);  // packed byte 2: 1 data + stop → idx=255
        }

        // BunchDataBits: SerializeInt against MaxPacket * 8 (ue5_primitives.h)
        uint16_t bunch_data_bits = static_cast<uint16_t>(8 + nmt_payload_bytes * 8);
        ue5::write_bunch_data_bits(bunch_buf, sizeof(bunch_buf), bunch_off, bunch_data_bits);

        // \u2500\u2500 NMT payload \u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, nmt_type, 8);
        for (size_t i = 0; i < nmt_payload_bytes; ++i)
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bunch_off, nmt_payload[i], 8);

        for (size_t bit = 0; bit < bunch_off; bit += 8) {
            const int n = static_cast<int>(std::min<size_t>(8, bunch_off - bit));
            ue5::write_bits(buf, sizeof(buf), off, ue5::read_bits_at(bunch_buf, sizeof(bunch_buf), bit, n), n);
        }

        // \u2500\u2500 Termination \u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500\u2500
        // Fix #15: extra sentinel bit for AoC data packets
        ue5::write_bits(buf, sizeof(buf), off, 1, 1);
        size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);

        uint16_t sent_seq = cs.out_seq;
        cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
        cs.reliable_seq++;

        int sent = host_.send(buf, pkt_len, client_addr);
        // Keep ch=0 NMT bunches (Challenge, Welcome) for reliable resend so a lost NMT packet cannot stall login (#1567).
        if (sent > 0) cs.reliable_resend.sent(sent_seq, ReliableFragment::of(0, bunch_buf, bunch_off));
        spdlog::info("[GameServer] >> {} to {} ({}B seq={} ack={} chSeq={})",
                     desc, key, pkt_len, sent_seq, cs.in_ack_seq, cs.reliable_seq - 1);
        spdlog::info("[GameServer]    hex: {}", ue5::hex_dump(buf, pkt_len, 256));

        if (sent <= 0)
            spdlog::error("[GameServer]    Send {} FAILED", desc);

        if (ProxyLogger::instance().enabled())
            ProxyLogger::instance().log_udp("S>C", key, buf, pkt_len, desc);
    }

    /// Build FString payload bytes: int32(SaveNum) + chars + null
    static void fstring_to_payload(std::vector<uint8_t>& out, const std::string& s) {
        if (s.empty()) {
            out.push_back(0); out.push_back(0);
            out.push_back(0); out.push_back(0);
        } else {
            int32_t save_num = static_cast<int32_t>(s.size() + 1); // include null
            out.push_back(save_num & 0xFF);
            out.push_back((save_num >> 8) & 0xFF);
            out.push_back((save_num >> 16) & 0xFF);
            out.push_back((save_num >> 24) & 0xFF);
            for (char c : s) out.push_back(static_cast<uint8_t>(c));
            out.push_back(0); // null terminator
        }
    }

    /// Send NMT_Challenge(3) with a random challenge string.
    void send_nmt_challenge(ClientState& cs, const sockaddr_in& addr,
                            const std::string& key) {
        auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        char ch_str[16];
        snprintf(ch_str, sizeof(ch_str), "%08X",
                 static_cast<uint32_t>(now & 0xFFFFFFFF));

        std::vector<uint8_t> payload;
        fstring_to_payload(payload, std::string(ch_str));

        // Challenge on channel 0 — already opened by client's NMT_Hello
        send_nmt(cs, addr, key, 3, payload.data(), payload.size(), "NMT_Challenge", true);
    }

    /// Send NMT_Welcome(1) with map, game mode, and redirect URL.
    void send_nmt_welcome(ClientState& cs, const sockaddr_in& addr,
                          const std::string& key) {
        std::vector<uint8_t> payload;
        // Map path — from captured real AoC server traffic
        fstring_to_payload(payload, "/Game/Levels/Verra_World_Master/Verra_World_Master");
        // GameMode class — from captured real AoC server traffic
        fstring_to_payload(payload, "/Game/GameBlueprints/AoCGameModeBaseBP.AoCGameModeBaseBP_C");
        // Redirect URL (empty)
        fstring_to_payload(payload, "");

        send_nmt(cs, addr, key, 1, payload.data(), payload.size(), "NMT_Welcome", true);
    }

private:
    ClientTable& clients_;
    std::mutex&  client_mu_;
    const std::unique_ptr<ReplayData>& replay_data_;
    Host&        host_;
    EntryTickets& tickets_;
    Stats        stats_;
    HandshakeLimiter limiter_;
    /// The key the cookie is signed with. Fresh per server start: a cookie
    /// from a previous run must not be accepted by this one.
    std::array<uint8_t, ue5_hs::SECRET_SIZE> hmac_secret_{};
};

}  // namespace aoc::net
