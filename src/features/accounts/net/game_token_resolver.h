#pragma once
// Whose game token is this? (docs/accounts.md "The game token"; plan 4.2.) What aoc_server asks when binding and rechecking a lobby stream: the
// token the launcher's tether handed the client (`auth_token`, session_token.h make_game_token) -> the account it names.
// parse_game_token -> SHA-256 of the secret -> account.resolve_game_token (the one account function the arise_server role
// may execute: STABLE, one primary-key read, no write). One database read per call: the lobby binds once, then rechecks
// caller-sensitive requests (public/placeholder replies are exempt). A token that is malformed, unknown, replaced, expired,
// of a revoked session or of an account that is
// no longer active, and a database that cannot answer, are all the same answer: nullopt (a refusal, never a pass).
// Before that read, a per-peer-address token bucket (rate_limits.h RateLimits::bind, AOC_AUTH_BIND_RATE_PER_MIN / _BURST) decides
// whether this peer may cost one: the database pool is shared with the world thread, and a flood of well-formed bogus tokens
// must not drain it. A refused peer gets the same nullopt as a bad token, without any database access.
// Nothing here logs, stores or throws a token.
#include "features/accounts/net/rate_limits.h"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::storage::pg {
class Database;
}

namespace aoc::accounts {

/// The development account (migration 73): the account of every lobby stream that presents no valid game token while
/// AOC_AUTH=allow. Its uuid 00000000-0000-0000-0000-000000000001 in the canonical spelling below.
inline constexpr std::string_view kDevAccountId = "00000000000000000000000000000001";
inline constexpr std::string_view kDevUsername = "emu_player";

/// The account behind a lobby stream.
struct Caller {
    std::string account_id;  ///< 32 lowercase hex digits (the JWT's account_id spelling); kDevAccountId for the development account
    std::string username;
    std::string session_id;  ///< the launcher session's uuid text (what a revocation names, plan 4.3); empty for the development account
};

inline Caller dev_caller() { return {std::string(kDevAccountId), std::string(kDevUsername), {}}; }

/// A uuid as 32 lowercase hex digits (dashes dropped, case folded); anything that is not a uuid is returned unchanged.
std::string canonical_account_id(std::string_view uuid);

/// The host part of a gRPC peer string ("ipv4:1.2.3.4:5678", "ipv6:[::1]:5678", "ipv6:%5B::1%5D:5678"); anything else is returned as it is.
std::string peer_host(std::string_view peer);

/// True for the spellings of this machine that `--game-ip` takes: 127.0.0.0/8, "localhost", "::1".
bool is_loopback_host(std::string_view host);

/// Why aoc_server must not start with this combination, empty when it may. `--proxy` forwards every lobby and auth call to the
/// real server before any binding happens (XClientServiceImpl::ProcessXClientMessage and AuthServiceImpl return before the
/// resolver), so AOC_AUTH=require together with it would be a promise nothing keeps.
std::string auth_startup_error(bool require_auth, bool proxy);

class GameTokenResolver {
public:
    /// session uuid text + SHA-256 of the secret as bytea text -> the caller, or nullopt (a refusal). `account_id` may be a dashed uuid.
    using Lookup = std::function<std::optional<Caller>(const std::string& session_uuid, const std::string& secret_hash_bytea)>;

    /// The database's account.resolve_game_token, over the server's own (restricted-role) pool.
    explicit GameTokenResolver(storage::pg::Database& database, const RateConfig& limits = {});
    /// A lookup of the caller's own: how tests drive the callers without a database.
    explicit GameTokenResolver(Lookup lookup, const RateConfig& limits = {});

    /// The caller a token names, or nullopt. `peer` is the gRPC peer string (ServerContext::peer()); a non-empty one is
    /// charged against the bind rate limit AFTER the token parses and BEFORE the lookup, an empty one is not limited.
    /// The development account is never the answer: its id is bound by dev_caller() in AOC_AUTH=allow only, and a session
    /// row that names it (a data error) must not hand out its rows in require mode.
    std::optional<Caller> resolve(std::string_view game_token, std::string_view peer = {}) const;

private:
    Lookup lookup_;
    std::unique_ptr<RateLimits> gate_;
    mutable std::atomic<uint64_t> limited_{0};  // refusals by the gate, for the log line (first 20, then every 1000th)
};

}  // namespace aoc::accounts
