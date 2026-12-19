#include "features/accounts/data/session_token.h"

#include "features/accounts/data/base64.h"
#include "util/secure_random.h"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <stdexcept>

namespace aoc::accounts {
namespace {

// RAND_bytes through util::secure_random, which aborts rather than return a guessable secret.
void random_into(uint8_t* out, size_t size) { util::secure_random(out, size); }

std::string_view view(const uint8_t* bytes, size_t size) { return {reinterpret_cast<const char*>(bytes), size}; }

}  // namespace

SessionToken mint_token() {
    SessionToken token;
    random_into(token.id.data(), token.id.size());
    random_into(token.secret.data(), token.secret.size());
    return token;
}

SessionToken with_new_secret(const SessionToken& token) {
    SessionToken next = token;
    random_into(next.secret.data(), next.secret.size());
    return next;
}

std::string to_string(const SessionToken& token) {
    return b64_encode(view(token.id.data(), token.id.size()), true) + "." +
           b64_encode(view(token.secret.data(), token.secret.size()), true);
}

std::optional<SessionToken> parse_token(std::string_view text) {
    if (text.size() != kTokenChars || text[22] != '.') return std::nullopt;
    const auto id = b64_decode(text.substr(0, 22), true);
    const auto secret = b64_decode(text.substr(23), true);
    if (!id || !secret || id->size() != 16 || secret->size() != 32) return std::nullopt;
    SessionToken token;
    for (size_t i = 0; i < 16; ++i) token.id[i] = static_cast<uint8_t>((*id)[i]);
    for (size_t i = 0; i < 32; ++i) token.secret[i] = static_cast<uint8_t>((*secret)[i]);
    return token;
}

std::string session_uuid(const SessionToken& token) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < token.id.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        out.push_back(digits[token.id[i] >> 4]);
        out.push_back(digits[token.id[i] & 0x0F]);
    }
    return out;
}

std::array<uint8_t, 32> secret_hash(const SessionToken& token) {
    std::array<uint8_t, 32> digest{};
    unsigned int length = 0;
    if (EVP_Digest(token.secret.data(), token.secret.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1 || length != 32)
        throw std::runtime_error("OpenSSL cannot compute SHA-256");
    return digest;
}

namespace {

std::string bytea_hex(const uint8_t* bytes, size_t size) {
    static const char* digits = "0123456789abcdef";
    std::string out = "\\x";
    for (size_t i = 0; i < size; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 0x0F]);
    }
    return out;
}

}  // namespace

std::string secret_hash_bytea(const SessionToken& token) {
    const auto digest = secret_hash(token);
    return bytea_hex(digest.data(), digest.size());
}

std::string sha256_bytea(std::string_view text) {
    std::array<uint8_t, 32> digest{};
    unsigned int length = 0;
    if (EVP_Digest(text.data(), text.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1 || length != 32)
        throw std::runtime_error("OpenSSL cannot compute SHA-256");
    return bytea_hex(digest.data(), digest.size());
}

std::string make_game_token(const SessionToken& token, std::string_view username, std::string_view account_id,
                            int64_t issued_at_unix, int64_t expires_at_unix) {
    std::string id_hex;  // the uuid as 32 hex digits, like the account_id of the generated tokens
    for (const char c : account_id)
        if (c != '-') id_hex.push_back(c);
    // ordered_json keeps the member order of auth_service.cpp generate_jwt.
    nlohmann::ordered_json user;
    user["token_type"] = "auth";
    user["username"] = username;
    user["account_id"] = id_hex;
    user["auth0_access_token"] = "";
    user["auth0_refresh_token"] = "";
    user["auth0_expire_time"] = expires_at_unix;
    user["is_steam_login"] = true;
    nlohmann::ordered_json payload;
    payload["iss"] = "ics_go";
    payload["sub"] = "auth";
    payload["exp"] = expires_at_unix;
    payload["iat"] = issued_at_unix;
    payload["jti"] = to_string(token);
    payload["User"] = std::move(user);
    uint8_t signature[32];
    random_into(signature, sizeof(signature));
    return b64_encode(R"({"alg":"HS256","typ":"JWT"})", true) + "." +
           b64_encode(payload.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace), true) + "." +
           b64_encode(view(signature, sizeof(signature)), true);
}

std::optional<SessionToken> parse_game_token(std::string_view text) {
    if (text.empty() || text.size() > kMaxGameTokenChars) return std::nullopt;
    const size_t first = text.find('.');
    if (first == std::string_view::npos) return std::nullopt;
    const size_t second = text.find('.', first + 1);
    if (second == std::string_view::npos || text.find('.', second + 1) != std::string_view::npos) return std::nullopt;
    const std::string_view header = text.substr(0, first), body = text.substr(first + 1, second - first - 1), signature = text.substr(second + 1);
    if (header.empty() || body.empty() || signature.empty()) return std::nullopt;
    if (!b64_decode(header, true) || !b64_decode(signature, true)) return std::nullopt;
    const auto payload = b64_decode(body, true);
    if (!payload) return std::nullopt;
    const auto json = nlohmann::json::parse(*payload, nullptr, false);
    if (!json.is_object()) return std::nullopt;
    const auto jti = json.find("jti");
    if (jti == json.end() || !jti->is_string()) return std::nullopt;
    return parse_token(jti->get_ref<const std::string&>());
}

}  // namespace aoc::accounts
