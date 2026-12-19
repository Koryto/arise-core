#pragma once
// Session tokens (docs/accounts.md). A token is two random values, a 128-bit session id and a 256-bit secret, written
//   <b64url(id)>.<b64url(secret)>            22 + 1 + 43 = 66 characters
// The database finds the session by its id (a primary key) and stores only SHA-256(secret): the secret is high-entropy,
// so no slow hash is needed, and a stolen database yields no usable token. Refresh token, access token and cookie of one
// session share the id and have secrets of their own. Nothing here is signed; the check is the database row.
// The game token below is the JWT-shaped wrapper (the retail client parses FAuthToken out of it,
// client type layout).
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

struct SessionToken {
    std::array<uint8_t, 16> id{};
    std::array<uint8_t, 32> secret{};
};

inline constexpr size_t kTokenChars = 22 + 1 + 43;

// A new id and secret from util::secure_random (OpenSSL RAND_bytes; the process aborts if it cannot deliver).
SessionToken mint_token();
// The same session id with a new secret (a rotated refresh token, a fresh access token).
SessionToken with_new_secret(const SessionToken& token);

std::string to_string(const SessionToken& token);
// Exactly 66 characters of the right alphabet with the dot in place; anything else (truncated, padded, a third part,
// a '+' or '/') is nullopt.
std::optional<SessionToken> parse_token(std::string_view text);

// The session id as the uuid text the database column takes (lowercase, 8-4-4-4-12).
std::string session_uuid(const SessionToken& token);
// SHA-256 of the secret.
std::array<uint8_t, 32> secret_hash(const SessionToken& token);
// ... as the bytea text a libpq parameter takes: "\x" and 64 lowercase hex digits.
std::string secret_hash_bytea(const SessionToken& token);

// SHA-256 of any text as the bytea text a libpq parameter takes: how an invite code is stored (account.invites.code_hash)
// and looked up. The admin tool writes the same value with hashlib.sha256(code.encode()).hexdigest().
std::string sha256_bytea(std::string_view text);

// ---- the game token (docs/accounts.md "The game token") ----
// What the launcher hands the game in the `auth_token` tag of the tether's open_session reply, and what the game answers the
// lobby stream and Tunnel/Open with. It is a second secret of an existing launcher session (stored as game_hash, one per
// session, replaced by every launch), wrapped like the JWTs the emulated auth service already hands this client
// (services/auth/auth_service.cpp generate_jwt):
//   b64url({"alg":"HS256","typ":"JWT"}) . b64url(payload) . b64url(32 random bytes)
//   payload: {"iss":"ics_go","sub":"auth","exp":..,"iat":..,"jti":"<to_string(token)>",
//             "User":{"token_type":"auth","username":..,"account_id":"<32 hex>","auth0_access_token":"",
//                     "auth0_refresh_token":"","auth0_expire_time":<exp>,"is_steam_login":true}}
// The signature is random and never checked, like the generated ones: the check is the database row found through `jti`.
// `jti` carries the session id and the secret in the opaque token spelling above (66 characters).
// `username` and `account_id` are for the client's FAuthToken only; nothing server-side trusts them.
// account_id is the account's uuid written as 32 hex digits (the generated tokens' form); a uuid with dashes is accepted.
std::string make_game_token(const SessionToken& token, std::string_view username, std::string_view account_id,
                            int64_t issued_at_unix, int64_t expires_at_unix);

// The session id and secret inside a game token, or nullopt for anything that is not exactly one: more than
// kMaxGameTokenChars, not three non-empty base64url parts, a payload that is not a JSON object, a `jti` that is not a
// session token. Neither the signature nor `exp` is looked at: the database row decides (resolve_game_token).
inline constexpr size_t kMaxGameTokenChars = 2048;
std::optional<SessionToken> parse_game_token(std::string_view text);

}  // namespace aoc::accounts
