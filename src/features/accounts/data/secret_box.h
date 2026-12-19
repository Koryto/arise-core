#pragma once
// Sealing a short secret under a process key with AES-256-GCM, so that the database holds only sealed bytes: a dump of
// account.accounts hands out no authenticator (docs/accounts.md "The dev tool"). The key is AOC_TOTP_KEY, 64 hex digits, kept
// in /etc/arise/auth.env beside the database password and nowhere else; losing it means every authenticator is enrolled again.
//
// Sealed layout: 12 bytes nonce (random per seal) | ciphertext (the secret's length) | 16 bytes tag. `open` refuses a sealed
// blob that was altered or sealed under another key.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

class SecretBox {
public:
    static constexpr size_t kKeyBytes = 32;
    static constexpr size_t kNonceBytes = 12;
    static constexpr size_t kTagBytes = 16;

    // From the key's 64 hex digits (either case); nullopt for anything else.
    static std::optional<SecretBox> from_hex(std::string_view hex);
    explicit SecretBox(std::array<uint8_t, kKeyBytes> key) : key_(key) {}

    std::string seal(std::string_view plain) const;
    std::optional<std::string> open(std::string_view sealed) const;

    // The bytea text a libpq parameter takes ("\x" and hex digits) of raw bytes, and the raw bytes of what PQgetvalue gives back
    // for a bytea column (the same "\x..." text, hex output format); nullopt for anything else.
    static std::string to_bytea(std::string_view bytes);
    static std::optional<std::string> from_bytea(std::string_view text);

private:
    std::array<uint8_t, kKeyBytes> key_;
};

}  // namespace aoc::accounts
