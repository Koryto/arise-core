#include "features/accounts/net/rate_limits.h"

#include "platform/win_sock_compat.h"

#include <algorithm>
#include <cstring>

namespace aoc::accounts {
namespace {

// splitmix64's finalizer: a full-avalanche mix of one word.
uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

uint64_t hash_text(std::string_view text, bool fold_case) {
    uint64_t h = 0xCBF29CE484222325ull;  // FNV-1a
    for (char c : text) {
        if (fold_case && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
    }
    return mix(h);
}

}  // namespace

uint64_t ip_key(std::string_view address, Scope scope) {
    char text[64];
    if (address.empty() || address.size() >= sizeof(text)) return hash_text(address, false);
    std::memcpy(text, address.data(), address.size());
    text[address.size()] = '\0';
    const auto v4_key = [scope](uint32_t host_order) {
        if (scope != Scope::Host) host_order &= 0xFFFFFF00u;  // /24
        return 0x0400000000000000ull | host_order;
    };
    in_addr v4{};
    if (inet_pton(AF_INET, text, &v4) == 1) return v4_key(ntohl(v4.s_addr));
    in6_addr v6{};
    if (inet_pton(AF_INET6, text, &v6) == 1) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&v6);
        static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        if (std::memcmp(bytes, mapped, 12) == 0)
            return v4_key((uint32_t(bytes[12]) << 24) | (uint32_t(bytes[13]) << 16) | (uint32_t(bytes[14]) << 8) | bytes[15]);
        uint64_t prefix = 0;
        for (int i = 0; i < 8; ++i) prefix = (prefix << 8) | bytes[i];
        if (scope == Scope::Wide) prefix &= ~uint64_t(0xFFFF);  // /48
        return mix(prefix) ^ 0x0600000000000000ull;
    }
    return hash_text(address, false);
}

RateLimits::RateLimits(const RateConfig& config, uint64_t salt) : config_(config), salt_(salt) {}

uint64_t RateLimits::tag_of(uint64_t key) const {
    const uint64_t tag = mix(key ^ salt_);
    return tag == 0 ? 1 : tag;  // 0 marks an empty bucket
}

// net_key 0 is "no network": the global, name-only count.
uint64_t RateLimits::name_tag(std::string_view name, uint64_t net_key) const {
    const uint64_t tag = mix(hash_text(name, true) ^ mix(net_key ^ salt_) ^ salt_);
    return tag == 0 ? 1 : tag;
}

RateVerdict RateLimits::take(Table& table, uint64_t key, int64_t now_s, uint32_t capacity, uint32_t per_seconds, uint32_t burst) {
    const uint64_t tag = tag_of(key);
    const uint64_t full = uint64_t(burst ? burst : capacity) * per_seconds;
    std::lock_guard lock(table.mutex);
    Bucket& bucket = table.buckets[tag % kBuckets];
    if (bucket.tag != tag) bucket = Bucket{tag, now_s, full};
    const int64_t elapsed = std::max<int64_t>(0, now_s - bucket.stamp_s);
    bucket.level = std::min<uint64_t>(full, bucket.level + uint64_t(elapsed) * capacity);
    bucket.stamp_s = now_s;
    if (bucket.level >= per_seconds) {
        bucket.level -= per_seconds;
        return {true, 0};
    }
    const uint64_t missing = per_seconds - bucket.level;
    return {false, static_cast<uint32_t>(std::max<uint64_t>(1, (missing + capacity - 1) / std::max<uint32_t>(1, capacity)))};
}

RateVerdict RateLimits::take_global(Global& global, int64_t now_s, uint32_t capacity, uint32_t per_seconds) {
    const uint64_t full = uint64_t(capacity) * per_seconds;
    std::lock_guard lock(global.mutex);
    Bucket& bucket = global.bucket;
    if (bucket.tag == 0) bucket = Bucket{1, now_s, full};
    const int64_t elapsed = std::max<int64_t>(0, now_s - bucket.stamp_s);
    bucket.level = std::min<uint64_t>(full, bucket.level + uint64_t(elapsed) * capacity);
    bucket.stamp_s = now_s;
    if (bucket.level >= per_seconds) {
        bucket.level -= per_seconds;
        return {true, 0};
    }
    const uint64_t missing = per_seconds - bucket.level;
    return {false, static_cast<uint32_t>(std::max<uint64_t>(1, (missing + capacity - 1) / std::max<uint32_t>(1, capacity)))};
}

RateVerdict RateLimits::login(uint64_t host_key, uint64_t wide_key, int64_t now_s) {
    if (const auto own = take(login_, host_key, now_s, config_.login_per_ip_per_min, 60); !own.allowed) return own;
    if (const auto wide = take(login_wide_, wide_key, now_s, config_.login_per_ip_per_min * 5, 60); !wide.allowed) return wide;
    return take_global(login_all_, now_s, config_.login_per_min, 60);
}

RateVerdict RateLimits::refresh(uint64_t ip, int64_t now_s) { return take(refresh_, ip, now_s, config_.refresh_per_ip_per_min, 60); }

RateVerdict RateLimits::registration(uint64_t ip, int64_t now_s) {
    const auto own = take(register_ip_, ip, now_s, config_.register_per_ip_per_hour, 3600);
    if (!own.allowed) return own;
    return take_global(register_all_, now_s, config_.register_per_hour, 3600);
}

// Per address only: the global brake on the sender is in the database (account.mail_allowed counts what was queued), so
// requests for addresses nobody has cannot use it up for everybody.
RateVerdict RateLimits::mail(uint64_t ip, int64_t now_s) { return take(mail_ip_, ip, now_s, config_.mail_per_ip_per_hour, 3600); }

RateVerdict RateLimits::support(uint64_t ip, int64_t now_s) { return take(support_ip_, ip, now_s, config_.support_per_ip_per_hour, 3600); }

RateVerdict RateLimits::bind(uint64_t ip, int64_t now_s) {
    return take(bind_ip_, ip, now_s, config_.bind_per_ip_per_min, 60, config_.bind_burst);
}

uint32_t RateLimits::blocked(FailureTable& table, uint64_t tag, int64_t now_s) {
    std::lock_guard lock(table.mutex);
    const Failures& entry = table.entries[tag % kBuckets];
    if (entry.tag != tag || entry.blocked_until_s <= now_s) return 0;
    return static_cast<uint32_t>(entry.blocked_until_s - now_s);
}

void RateLimits::failed(FailureTable& table, uint64_t tag, int64_t now_s, uint32_t free_failures) {
    std::lock_guard lock(table.mutex);
    Failures& entry = table.entries[tag % kBuckets];
    if (entry.tag != tag || now_s - entry.last_s > kBackoffForgetSeconds) entry = Failures{tag, 0, now_s, 0};
    ++entry.count;
    entry.last_s = now_s;
    if (entry.count > free_failures) {
        const uint32_t shift = std::min<uint32_t>(entry.count - free_failures - 1, 20);
        entry.blocked_until_s = now_s + std::min<uint32_t>(uint32_t(1) << shift, kMaxBackoffSeconds);
    }
}

uint32_t RateLimits::name_blocked_for(std::string_view name, uint64_t net_key, int64_t now_s) {
    return std::max(blocked(names_, name_tag(name, net_key), now_s), blocked(names_all_, name_tag(name, 0), now_s));
}

void RateLimits::name_failed(std::string_view name, uint64_t net_key, int64_t now_s) {
    failed(names_, name_tag(name, net_key), now_s, kFreeFailures);
    failed(names_all_, name_tag(name, 0), now_s, kGlobalFreeFailures);
}

void RateLimits::name_succeeded(std::string_view name, uint64_t net_key) {
    const auto clear = [](FailureTable& table, uint64_t tag) {
        std::lock_guard lock(table.mutex);
        Failures& entry = table.entries[tag % kBuckets];
        if (entry.tag == tag) entry = Failures{};
    };
    clear(names_, name_tag(name, net_key));
    clear(names_all_, name_tag(name, 0));
}

}  // namespace aoc::accounts
