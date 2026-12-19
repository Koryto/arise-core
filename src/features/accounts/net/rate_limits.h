#pragma once
// Rate limits for the account API (docs/accounts.md, plan 3.3). Fixed tables of 4096 token buckets keyed by a salted
// 64-bit hash: no allocation after construction, constant memory whatever an attacker sends, one mutex per table.
//
// A bucket holds the whole number of "units" a key may still spend. A limit of `capacity` hits per `per_seconds` is
// capacity * per_seconds units in a full bucket, a hit costs per_seconds units, and every elapsed second refills
// capacity units, so no fractions are needed. Two keys that share a bucket (a hash collision) do not share their state:
// the second one finds the tag of the first, takes the bucket over and starts full. ponytail: an attacker with many
// addresses can flush the table and so reset its own keys; the per-IP limit then is only as good as the number of
// addresses it holds, which is the most any per-IP limit gives. A bigger table or an LRU is the upgrade.
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>

namespace aoc::accounts {

struct RateVerdict {
    bool allowed = true;
    uint32_t retry_after_s = 0;  // when refused: whole seconds until one hit fits, at least 1
};

struct RateConfig {
    uint32_t login_per_ip_per_min = 10;        // AOC_LOGIN_PER_IP_PER_MIN
    uint32_t login_per_min = 600;              // AOC_LOGIN_PER_MIN: all addresses together, the brake on the hashing CPU
    uint32_t register_per_ip_per_hour = 3;     // AOC_REGISTER_PER_IP_PER_HOUR
    uint32_t register_per_hour = 60;           // AOC_REGISTER_PER_HOUR
    uint32_t refresh_per_ip_per_min = 60;      // plan 3.3: not a registry row
    uint32_t mail_per_ip_per_hour = 5;         // AOC_MAIL_PER_IP_PER_HOUR: requests that can send a mail (resend, reset, a new address)
    uint32_t bind_per_ip_per_min = 30;         // AOC_AUTH_BIND_RATE_PER_MIN: game-token lookups (a database read each) per peer address
    uint32_t bind_burst = 10;                  // AOC_AUTH_BIND_BURST: how many of them may come at once
    uint32_t support_per_ip_per_hour = 60;     // a ticket owner's writes: replies, closes, screenshots
};

// How much of an address a key keeps: Host is one IPv4 address (/32) or one IPv6 /64; Backoff is the network a username's
// failures are counted per, an IPv4 /24 or an IPv6 /64; Wide is the looser sign-in key, an IPv4 /24 or an IPv6 /48 (a
// customer of a provider is handed a /48 or more, and may rotate through all its /64s).
enum class Scope { Host, Backoff, Wide };

// The key of a client address in that scope; an IPv4 address inside an IPv4-mapped IPv6 one is the IPv4 address. Text that is
// no address is hashed as it is. (arise_auth refuses a request without a valid address before it gets here.) Does not allocate.
uint64_t ip_key(std::string_view address, Scope scope = Scope::Host);

class RateLimits {
public:
    static constexpr size_t kBuckets = 4096;
    // Repeated failures for one username (plan 3.3), counted per (name, network) so that nobody can lock another person's
    // account out from their own address: the first four cost nothing, from the fifth on the pair is blocked for 1 s, 2 s,
    // 4 s, ... up to kMaxBackoffSeconds. A failure older than kBackoffForgetSeconds starts the count over. The same count by
    // name alone, over all networks, only starts at kGlobalFreeFailures: the brake on an attack spread over many addresses
    // (it can lock a name for up to 15 minutes at a time, which is the price).
    static constexpr uint32_t kFreeFailures = 4;
    static constexpr uint32_t kGlobalFreeFailures = 50;
    static constexpr uint32_t kMaxBackoffSeconds = 15 * 60;
    static constexpr int64_t kBackoffForgetSeconds = 60 * 60;

    // `salt` should be random per process, so a client cannot choose keys that collide.
    RateLimits(const RateConfig& config, uint64_t salt);
    RateLimits(const RateLimits&) = delete;
    RateLimits& operator=(const RateLimits&) = delete;

    // The address's own allowance, then its /24 or /48 (five times as much), then the global one (login_per_min).
    RateVerdict login(uint64_t host_key, uint64_t wide_key, int64_t now_s);
    // The address's own allowance first, then the global one; a refusal by the first leaves the second untouched.
    RateVerdict registration(uint64_t ip, int64_t now_s);
    RateVerdict refresh(uint64_t ip, int64_t now_s);
    // A request that may cause a mail: the address's own allowance, then the global one (like registration).
    RateVerdict mail(uint64_t ip, int64_t now_s);
    // A game-token lookup of aoc_server (a lobby bind, an ics_auth call, a Play re-check): bind_per_ip_per_min sustained, bind_burst at once.
    RateVerdict bind(uint64_t ip, int64_t now_s);
    // A ticket owner's write (a reply, a close, a screenshot), a player's or a guest's: per address only.
    RateVerdict support(uint64_t ip, int64_t now_s);

    // Seconds the name is blocked for from this network (net_key = ip_key(address, Scope::Backoff)), 0 when it is free; the
    // larger of the per-network and the global count. The name is compared ignoring ASCII case.
    uint32_t name_blocked_for(std::string_view name, uint64_t net_key, int64_t now_s);
    void name_failed(std::string_view name, uint64_t net_key, int64_t now_s);
    // A right password ends both counts.
    void name_succeeded(std::string_view name, uint64_t net_key);

private:
    struct Bucket {
        uint64_t tag = 0;
        int64_t stamp_s = 0;
        uint64_t level = 0;
    };
    struct Failures {
        uint64_t tag = 0;
        uint32_t count = 0;
        int64_t last_s = 0;
        int64_t blocked_until_s = 0;
    };
    struct Table {
        std::mutex mutex;
        Bucket buckets[kBuckets];
    };
    struct Global {
        std::mutex mutex;
        Bucket bucket;
    };
    struct FailureTable {
        std::mutex mutex;
        Failures entries[kBuckets];
    };

    // burst 0: a full bucket holds `capacity` hits; else `burst` (a rate of `capacity` per `per_seconds` that allows `burst` at once).
    RateVerdict take(Table& table, uint64_t key, int64_t now_s, uint32_t capacity, uint32_t per_seconds, uint32_t burst = 0);
    static RateVerdict take_global(Global& global, int64_t now_s, uint32_t capacity, uint32_t per_seconds);
    uint64_t tag_of(uint64_t key) const;
    uint64_t name_tag(std::string_view name, uint64_t net_key) const;
    static uint32_t blocked(FailureTable& table, uint64_t tag, int64_t now_s);
    static void failed(FailureTable& table, uint64_t tag, int64_t now_s, uint32_t free_failures);

    RateConfig config_;
    uint64_t salt_;
    Table login_, login_wide_, register_ip_, refresh_, mail_ip_, bind_ip_, support_ip_;
    Global login_all_, register_all_;
    FailureTable names_, names_all_;
};

}  // namespace aoc::accounts
