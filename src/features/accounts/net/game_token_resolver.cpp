#include "features/accounts/net/game_token_resolver.h"

#include "features/accounts/data/session_token.h"
#include "features/accounts/storage/account_store.h"

#include "util/secure_random.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <memory>

#include <spdlog/spdlog.h>

namespace aoc::accounts {

std::string canonical_account_id(std::string_view uuid) {
    std::string out;
    out.reserve(32);
    for (const char c : uuid)
        if (c != '-') out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out.size() == 32 ? out : std::string(uuid);
}

std::string peer_host(std::string_view peer) {
    // grpc: "ipv4:<host>:<port>", "ipv6:[<host>]:<port>" (some versions percent-encode the brackets); "unix:<path>" and the like stay whole.
    if (peer.rfind("ipv4:", 0) == 0) {
        peer.remove_prefix(5);
        return std::string(peer.substr(0, peer.rfind(':')));
    }
    if (peer.rfind("ipv6:", 0) == 0) {
        peer.remove_prefix(5);
        const size_t bracket = peer.find('['), encoded = peer.find("%5B");
        peer.remove_prefix(bracket != std::string_view::npos ? bracket + 1 : encoded != std::string_view::npos ? encoded + 3 : 0);
        size_t end = peer.find(']');
        if (end == std::string_view::npos) end = peer.find("%5D");
        if (end == std::string_view::npos) end = peer.rfind(':');
        return std::string(peer.substr(0, end));
    }
    return std::string(peer);
}

bool is_loopback_host(std::string_view host) {
    return host == "localhost" || host == "::1" || host.rfind("127.", 0) == 0;
}

std::string auth_startup_error(bool require_auth, bool proxy) {
    return require_auth && proxy
               ? "AOC_AUTH=require cannot be combined with --proxy: proxy mode forwards every lobby and auth call to the real server "
                 "before any game token is looked at, so nothing would be required"
               : std::string();
}

GameTokenResolver::GameTokenResolver(Lookup lookup, const RateConfig& limits) : lookup_(std::move(lookup)) {
    uint64_t salt = 0;
    aoc::util::secure_random(reinterpret_cast<uint8_t*>(&salt), sizeof(salt));
    gate_ = std::make_unique<RateLimits>(limits, salt);
}

GameTokenResolver::GameTokenResolver(storage::pg::Database& database, const RateConfig& limits) {
    uint64_t salt = 0;
    aoc::util::secure_random(reinterpret_cast<uint8_t*>(&salt), sizeof(salt));
    gate_ = std::make_unique<RateLimits>(limits, salt);
    const auto store = std::make_shared<AccountStore>(database);
    lookup_ = [store](const std::string& session_uuid, const std::string& secret_hash_bytea) -> std::optional<Caller> {
        const auto who = store->resolve_game_token(session_uuid, secret_hash_bytea);
        if (!who) return std::nullopt;
        return Caller{canonical_account_id(who->account_id), who->username, session_uuid};
    };
}

std::optional<Caller> GameTokenResolver::resolve(std::string_view game_token, std::string_view peer) const {
    const auto token = parse_game_token(game_token);
    if (!token || !lookup_) return std::nullopt;
    if (!peer.empty()) {
        const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!gate_->bind(ip_key(peer_host(peer)), now_s).allowed) {
            // No database access for a peer over its allowance; the same answer as a bad token. First 20, then every 1000th (a flood is not a log flood).
            const uint64_t n = ++limited_;
            if (n <= 20 || n % 1000 == 0)
                spdlog::warn("[Auth] game-token lookups rate-limited for {} (refusal #{}; AOC_AUTH_BIND_RATE_PER_MIN)", peer_host(peer), n);
            return std::nullopt;
        }
    }
    try {
        auto caller = lookup_(session_uuid(*token), secret_hash_bytea(*token));
        if (caller && canonical_account_id(caller->account_id) == kDevAccountId) {
            spdlog::warn("[Auth] a session names the development account: refused");
            return std::nullopt;
        }
        if (caller) {
            caller->account_id = canonical_account_id(caller->account_id);
            if (caller->session_id.empty()) caller->session_id = session_uuid(*token);
        }
        return caller;
    } catch (const storage::pg::DatabaseError& error) {
        // The sqlstate only: the message of a failed statement is not ours to forward, and the token never goes into a log.
        spdlog::warn("[Auth] resolve_game_token failed (sqlstate {}); the token is refused", error.sqlstate().empty() ? "?" : error.sqlstate());
    } catch (const std::exception&) {
        spdlog::warn("[Auth] resolve_game_token failed; the token is refused");
    }
    return std::nullopt;
}

}  // namespace aoc::accounts
