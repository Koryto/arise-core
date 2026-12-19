#include "net/connection/udp_tunnel.h"

#include "util/secure_random.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/opensslv.h>

#include <algorithm>
#include <cstring>
#include <mutex>

static_assert(OPENSSL_VERSION_MAJOR >= 3, "EVP_CIPHER_fetch and EVP_EncryptInit_ex2 need OpenSSL 3");

namespace aoc::net {

namespace udp_tunnel {
namespace {

void put_u64_le(uint8_t* out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(value >> (8 * i));
}
uint64_t get_u64_le(const uint8_t* in) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(in[i]) << (8 * i);
    return value;
}

// Fetched once for the process; the fetch is the expensive part, and the object lives until exit.
const EVP_CIPHER* chacha20_poly1305() {
    static const EVP_CIPHER* cipher = EVP_CIPHER_fetch(nullptr, "ChaCha20-Poly1305", nullptr);
    return cipher;
}

// One context per thread, re-keyed by EVP_*Init_ex2 for every datagram: ChaCha has no key schedule worth
// caching, so tunnels share contexts and no per-tunnel lock is needed. The cipher is passed on a context's first
// Init only: passing it again makes OpenSSL allocate a fresh provider context every time (measured, 3.6.5:
// one allocation per call), passing nullptr re-keys the one it has.
struct ThreadContext {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    bool primed = false;
    ~ThreadContext() { EVP_CIPHER_CTX_free(ctx); }
    // The cipher argument for the next Init: the real one the first time, null after.
    const EVP_CIPHER* next_cipher() {
        const EVP_CIPHER* cipher = primed ? nullptr : chacha20_poly1305();
        primed = true;
        return cipher;
    }
};
// Encrypting and decrypting each have their own, so a context never switches direction.
ThreadContext& thread_context(bool encrypt) {
    thread_local ThreadContext sealing, opening;
    return encrypt ? sealing : opening;
}

}  // namespace

void hkdf_sha256_extract(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len, uint8_t prk[32]) {
    unsigned int length = 32;
    HMAC(EVP_sha256(), salt, static_cast<int>(salt_len), ikm, ikm_len, prk, &length);
}

void hkdf_sha256_expand(const uint8_t prk[32], const uint8_t* info, size_t info_len, uint8_t* okm, size_t okm_len) {
    // T(i) = HMAC(PRK, T(i-1) || info || i); the info here is at most 16 bytes, but the function is general.
    std::vector<uint8_t> input;
    uint8_t block[32];
    size_t have = 0;
    for (uint8_t i = 1; have < okm_len; ++i) {
        input.assign(block, block + (i == 1 ? 0 : 32));
        input.insert(input.end(), info, info + info_len);
        input.push_back(i);
        unsigned int length = 32;
        HMAC(EVP_sha256(), prk, 32, input.data(), input.size(), block, &length);
        const size_t take = std::min<size_t>(32, okm_len - have);
        std::memcpy(okm + have, block, take);
        have += take;
    }
}

Keys derive_keys(const uint8_t secret[32], uint64_t conn_id) {
    // salt = "arise-udp-v1" || conn_id (u64 LE): PLAN 2.2, 20 bytes.
    uint8_t salt[12 + 8];
    std::memcpy(salt, "arise-udp-v1", 12);
    put_u64_le(salt + 12, conn_id);
    uint8_t prk[32];
    hkdf_sha256_extract(salt, sizeof(salt), secret, 32, prk);

    const auto expand = [&prk](const char* label, uint8_t* out, size_t length) {
        hkdf_sha256_expand(prk, reinterpret_cast<const uint8_t*>(label), std::strlen(label), out, length);
    };
    Keys keys;
    expand("c2s key", keys.c2s.key, 32);
    expand("c2s iv", keys.c2s.iv, 12);
    expand("s2c key", keys.s2c.key, 32);
    expand("s2c iv", keys.s2c.iv, 12);
    return keys;
}

bool aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, uint8_t* data,
               size_t n, uint8_t tag[16]) {
    ThreadContext& holder = thread_context(true);
    EVP_CIPHER_CTX* ctx = holder.ctx;
    int out = 0;
    return EVP_EncryptInit_ex2(ctx, holder.next_cipher(), key, nonce, nullptr) == 1 &&
           EVP_EncryptUpdate(ctx, nullptr, &out, aad, static_cast<int>(aad_len)) == 1 &&
           EVP_EncryptUpdate(ctx, data, &out, data, static_cast<int>(n)) == 1 &&
           EVP_EncryptFinal_ex(ctx, data + n, &out) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, tag) == 1;
}

bool aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, uint8_t* data,
               size_t n, const uint8_t tag[16]) {
    ThreadContext& holder = thread_context(false);
    EVP_CIPHER_CTX* ctx = holder.ctx;
    int out = 0;
    uint8_t expected[16];
    std::memcpy(expected, tag, 16);  // EVP_CTRL_AEAD_SET_TAG takes a non-const pointer
    uint8_t scratch[1];
    return EVP_DecryptInit_ex2(ctx, holder.next_cipher(), key, nonce, nullptr) == 1 &&
           EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, 16, expected) == 1 &&
           EVP_DecryptUpdate(ctx, nullptr, &out, aad, static_cast<int>(aad_len)) == 1 &&
           EVP_DecryptUpdate(ctx, data, &out, data, static_cast<int>(n)) == 1 &&
           EVP_DecryptFinal_ex(ctx, scratch, &out) == 1;  // the tag check; the cipher is a stream, so out == 0
}

void make_nonce(const uint8_t iv[12], uint64_t counter, uint8_t nonce[12]) {
    std::memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; ++i) nonce[4 + i] ^= static_cast<uint8_t>(counter >> (8 * i));
}

size_t seal_packet(uint8_t* buf, size_t n, const DirectionKeys& keys, uint64_t conn_id, uint64_t counter) {
    if (n > kMaxInner) return 0;
    buf[0] = kVersion;
    put_u64_le(buf + 1, conn_id);
    put_u64_le(buf + 9, counter);
    uint8_t nonce[12];
    make_nonce(keys.iv, counter, nonce);
    uint8_t* const payload = buf + kHeaderSize;
    if (!aead_seal(keys.key, nonce, buf, kHeaderSize, payload, n, payload + n)) return 0;
    return kHeaderSize + n + kTagSize;
}

bool parse_header(const uint8_t* buf, size_t len, uint64_t& conn_id, uint64_t& counter) {
    if (len < kOverhead || len > kMaxOuter || buf[0] != kVersion) return false;
    conn_id = get_u64_le(buf + 1);
    counter = get_u64_le(buf + 9);
    return true;
}

long open_packet(uint8_t* buf, size_t len, const DirectionKeys& keys, uint64_t counter) {
    const size_t n = len - kOverhead;
    uint8_t nonce[12];
    make_nonce(keys.iv, counter, nonce);
    uint8_t* const payload = buf + kHeaderSize;
    return aead_open(keys.key, nonce, buf, kHeaderSize, payload, n, payload + n) ? static_cast<long>(n) : -1;
}

}  // namespace udp_tunnel

// ── ReplayWindow ────────────────────────────────────────────────────────────

void ReplayWindow::reset() {
    top_ = 0;
    std::fill(std::begin(bits_), std::end(bits_), uint64_t{0});
    bits_[0] = 1;  // counter 0 is never sent
}

ReplayWindow::Verdict ReplayWindow::check(uint64_t counter) const {
    if (counter > top_) return Verdict::Ok;
    if (top_ - counter >= kWindow) return Verdict::TooOld;
    return (bits_[(counter >> 6) % kWords] >> (counter & 63)) & 1 ? Verdict::Replayed : Verdict::Ok;
}

bool ReplayWindow::commit(uint64_t counter) {
    bool newest = false;
    if (counter > top_) {
        // Words the window enters are cleared before any bit in them is set (RFC 6479 section 3).
        const uint64_t gap = (counter >> 6) - (top_ >> 6);
        if (gap >= kWords)
            std::fill(std::begin(bits_), std::end(bits_), uint64_t{0});
        else
            for (uint64_t i = 1; i <= gap; ++i) bits_[((top_ >> 6) + i) % kWords] = 0;
        top_ = counter;
        newest = true;
    } else if (top_ - counter >= kWindow) {
        return false;  // too old to record; the caller's check said so
    }
    bits_[(counter >> 6) % kWords] |= uint64_t{1} << (counter & 63);
    return newest;
}

// ── UdpTunnels ──────────────────────────────────────────────────────────────

namespace {

uint64_t pack_peer(const sockaddr_in& addr) {
    return static_cast<uint64_t>(addr.sin_addr.s_addr) << 16 | addr.sin_port;
}

int64_t to_ns(UdpTunnels::Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}

}  // namespace

UdpTunnels::UdpTunnels(size_t slots, uint64_t source_salt, std::chrono::seconds idle_timeout)
    : slots_(slots), sources_(kSourceBuckets), source_salt_(source_salt), idle_timeout_(idle_timeout) {
    if (source_salt_ == 0) aoc::util::secure_random(reinterpret_cast<uint8_t*>(&source_salt_), sizeof(source_salt_));
}

sockaddr_in UdpTunnels::virtual_address(size_t slot, uint16_t generation) const {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    // 240.0.(slot>>8).(slot&0xFF); the port is the slot's generation, never 0 (PLAN 2.3).
    addr.sin_addr.s_addr = htonl(0xF0000000u | static_cast<uint32_t>(slot & 0xFFFF));
    addr.sin_port = htons(generation);
    return addr;
}

bool UdpTunnels::is_virtual(const sockaddr_in& addr) {
    return (ntohl(addr.sin_addr.s_addr) >> 28) == 0xF;
}

size_t UdpTunnels::open_count() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return by_conn_id_.size();
}

void UdpTunnels::close_slot(size_t index) {
    Slot& slot = slots_[index];
    by_conn_id_.erase(slot.conn_id);
    slot.conn_id = 0;  // a slot is in use exactly while its conn_id is not 0
    slot.account.clear();
    std::memset(&slot.keys, 0, sizeof(slot.keys));
}

std::optional<UdpTunnels::Opened> UdpTunnels::open(std::string_view account, Clock::time_point now) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    // One tunnel per account: the new launch evicts the old.
    for (size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].conn_id != 0 && slots_[i].account == account) close_slot(i);

    // ponytail: linear scan for a free slot (4096, once per client launch); add a free list if open ever gets hot.
    size_t index = slots_.size();
    for (size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].conn_id == 0) { index = i; break; }
    if (index == slots_.size()) return std::nullopt;

    Opened opened{};
    do {
        aoc::util::secure_random(reinterpret_cast<uint8_t*>(&opened.conn_id), sizeof(opened.conn_id));
    } while (opened.conn_id == 0 || by_conn_id_.count(opened.conn_id) != 0);
    aoc::util::secure_random(opened.secret.data(), opened.secret.size());

    Slot& slot = slots_[index];
    slot.conn_id = opened.conn_id;
    slot.generation = slot.generation == 0xFFFF ? uint16_t{1} : static_cast<uint16_t>(slot.generation + 1);  // never 0
    slot.account = std::string(account);
    slot.keys = udp_tunnel::derive_keys(opened.secret.data(), opened.conn_id);
    slot.tx_counter.store(0, std::memory_order_relaxed);
    slot.rx.reset();
    slot.peer.store(0, std::memory_order_relaxed);
    slot.last_rx_ns.store(to_ns(now), std::memory_order_relaxed);
    slot.bucket_tokens = kRateBurst;
    slot.bucket_last = now;
    by_conn_id_.emplace(opened.conn_id, index);

    opened.virtual_addr = virtual_address(index, slot.generation);
    return opened;
}

std::optional<UdpTunnels::Inbound> UdpTunnels::open_in_place(uint8_t* buf, size_t len, const sockaddr_in& from,
                                                             Clock::time_point now) {
    // 1. version and length.
    uint64_t conn_id = 0, counter = 0;
    if (len > udp_tunnel::kMaxOuter) { stats_.oversize.fetch_add(1, std::memory_order_relaxed); return std::nullopt; }
    if (!udp_tunnel::parse_header(buf, len, conn_id, counter)) {
        stats_.malformed.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    // 2. The per-source guard: the one cost an unauthenticated sender is charged, before any lookup or crypto.
    {
        const uint64_t mixed = (static_cast<uint64_t>(from.sin_addr.s_addr) ^ source_salt_) * 0x9E3779B97F4A7C15ull;
        SourceBucket& source = sources_[(mixed >> 32) % sources_.size()];
        const double elapsed = std::chrono::duration<double>(now - source.last).count();
        if (elapsed > 0) {
            source.tokens = std::min(kSourceBurst, source.tokens + elapsed * kSourceRatePerSecond);
            source.last = now;
        }
        if (source.tokens < 1) { stats_.source_limited.fetch_add(1, std::memory_order_relaxed); return std::nullopt; }
        source.tokens -= 1;
    }

    std::shared_lock<std::shared_mutex> lock(mutex_);
    // 3. conn_id (the map only holds tunnels in use).
    const auto found = by_conn_id_.find(conn_id);
    if (found == by_conn_id_.end()) {
        stats_.unknown_conn.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }
    const size_t index = found->second;
    Slot& slot = slots_[index];

    // 4. Replay window, check only.
    switch (slot.rx.check(counter)) {
        case ReplayWindow::Verdict::Replayed: stats_.replayed.fetch_add(1, std::memory_order_relaxed); return std::nullopt;
        case ReplayWindow::Verdict::TooOld: stats_.too_old.fetch_add(1, std::memory_order_relaxed); return std::nullopt;
        case ReplayWindow::Verdict::Ok: break;
    }

    // 5. Authenticate and decrypt. A failure is a silent drop and a count, nothing more: it never closes the
    // tunnel (conn_id is public, so a failure budget would be a kill switch for anyone who sees it).
    const long n = udp_tunnel::open_packet(buf, len, slot.keys.c2s, counter);
    if (n < 0) {
        stats_.bad_tag.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }

    // 6. Only an authenticated datagram moves the window, and the counter is spent before the rate check, so a
    // datagram dropped for rate cannot be replayed later when the bucket has refilled.
    // 7. The newest one is also where the launcher is now.
    if (slot.rx.commit(counter)) {
        slot.peer.store(pack_peer(from), std::memory_order_relaxed);
        slot.last_rx_ns.store(to_ns(now), std::memory_order_relaxed);
    }

    // 8. The tunnel's own rate, charged only to authenticated datagrams.
    {
        const double elapsed = std::chrono::duration<double>(now - slot.bucket_last).count();
        if (elapsed > 0) {
            slot.bucket_tokens = std::min(kRateBurst, slot.bucket_tokens + elapsed * kRatePerSecond);
            slot.bucket_last = now;
        }
        if (slot.bucket_tokens < 1) { stats_.rate_limited.fetch_add(1, std::memory_order_relaxed); return std::nullopt; }
        slot.bucket_tokens -= 1;
    }

    // 9. An empty datagram is a keepalive and stops here.
    if (n == 0) { stats_.keepalives.fetch_add(1, std::memory_order_relaxed); return std::nullopt; }
    return Inbound{buf + udp_tunnel::kHeaderSize, static_cast<size_t>(n), virtual_address(index, slot.generation)};
}

int UdpTunnels::seal(const uint8_t* data, size_t len, const sockaddr_in& virt, uint8_t* out, sockaddr_in& to) {
    if (len > udp_tunnel::kMaxInner) { stats_.oversize.fetch_add(1, std::memory_order_relaxed); return -1; }

    std::shared_lock<std::shared_mutex> lock(mutex_);
    // Only addresses this table hands out (240.0.x.y): one in another range whose low 16 bits and port happen to
    // match a live slot is not ours.
    if (!is_virtual(virt) || (ntohl(virt.sin_addr.s_addr) >> 16) != 0xF000) { stats_.stale_send.fetch_add(1, std::memory_order_relaxed); return -1; }
    const size_t index = ntohl(virt.sin_addr.s_addr) & 0xFFFF;
    if (index >= slots_.size()) { stats_.stale_send.fetch_add(1, std::memory_order_relaxed); return -1; }
    Slot& slot = slots_[index];
    if (slot.conn_id == 0 || slot.generation != ntohs(virt.sin_port)) {
        stats_.stale_send.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    const uint64_t peer = slot.peer.load(std::memory_order_relaxed);
    if (peer == 0) { stats_.stale_send.fetch_add(1, std::memory_order_relaxed); return -1; }  // nothing heard yet

    std::memcpy(out + udp_tunnel::kHeaderSize, data, len);
    const uint64_t counter = slot.tx_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    const size_t total = udp_tunnel::seal_packet(out, len, slot.keys.s2c, slot.conn_id, counter);
    if (total == 0) return -1;

    to = sockaddr_in{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = static_cast<uint32_t>(peer >> 16);
    to.sin_port = static_cast<uint16_t>(peer & 0xFFFF);
    return static_cast<int>(total);
}

int UdpTunnels::seal_and_send(SOCKET sock, const uint8_t* data, size_t len, const sockaddr_in& virt) {
    // Sealed in a thread-local buffer: no allocation, and nothing shared between senders.
    thread_local uint8_t out[udp_tunnel::kMaxOuter];
    sockaddr_in to{};
    const int total = seal(data, len, virt, out, to);
    if (total < 0) return -1;
    return static_cast<int>(sendto(sock, reinterpret_cast<const char*>(out), total, 0,
                                   reinterpret_cast<const sockaddr*>(&to), sizeof(to)));
}

std::optional<std::string> UdpTunnels::account_of(const sockaddr_in& virt) const {
    // Same address check as seal_and_send: only exactly 240.0.x.y is ours.
    if (!is_virtual(virt) || (ntohl(virt.sin_addr.s_addr) >> 16) != 0xF000) return std::nullopt;
    const size_t index = ntohl(virt.sin_addr.s_addr) & 0xFFFF;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (index >= slots_.size()) return std::nullopt;
    const Slot& slot = slots_[index];
    if (slot.conn_id == 0 || slot.generation != ntohs(virt.sin_port)) return std::nullopt;
    return slot.account;
}

std::optional<UdpTunnels::Idle> UdpTunnels::idle_of(std::string_view account, Clock::time_point now) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const Slot& slot : slots_) {
        if (slot.conn_id == 0 || slot.account != account) continue;
        const auto since = std::chrono::nanoseconds(to_ns(now) - slot.last_rx_ns.load(std::memory_order_relaxed));
        // peer is set by the first authenticated datagram (open_in_place, step 7) and only then.
        return Idle{std::chrono::duration_cast<std::chrono::seconds>(since), slot.peer.load(std::memory_order_relaxed) != 0};
    }
    return std::nullopt;
}

size_t UdpTunnels::expire(Clock::time_point now, std::vector<sockaddr_in>* expired) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    size_t closed = 0;
    const int64_t cutoff = to_ns(now) - std::chrono::duration_cast<std::chrono::nanoseconds>(idle_timeout_).count();
    for (size_t i = 0; i < slots_.size(); ++i) {
        Slot& slot = slots_[i];
        if (slot.conn_id == 0) continue;
        if (slot.last_rx_ns.load(std::memory_order_relaxed) < cutoff) {
            if (expired) expired->push_back(virtual_address(i, slot.generation));
            close_slot(i);
            ++closed;
        }
    }
    return closed;
}

}  // namespace aoc::net
